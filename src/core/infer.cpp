#include "core/infer.h"
#include "core/aaclip.h"

#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <onnxruntime_c_api.h>
// ⚠️ 必须显式包含：1.30 把 OrtSessionOptionsAppendExecutionProvider_CPU
//    从 onnxruntime_c_api.h 挪到了 cpu_provider_factory.h，而
//    onnxruntime_cxx_inline.h 里的 AppendExecutionProvider_CPU 会调用它。
//    不包含的话只在实例化那行才报错，报错信息还指向 ORT 内部，很容易误判。
#include <cpu_provider_factory.h>
#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>

namespace weld {
namespace {

/// 精度策略：FP32 与 Python 版一致。
constexpr ONNXTensorElementDataType kTensorType = ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT;

/// Ort::Session 的模型路径参数类型是 ORTCHAR_T：Windows 上是 wchar_t、
/// POSIX 上是 char。必须按平台给出对应的原生字符串 —— 直接传
/// `toUtf8().constData()` 在 Linux 上成立（char），在 Windows 上会因
/// `const char*` 无法转成 `const wchar_t*` 报 C2665，编不过。
std::basic_string<ORTCHAR_T> toOrtPath(const QString& path) {
#ifdef _WIN32
    return path.toStdWString();
#else
    return path.toUtf8().toStdString();
#endif
}

}  // namespace

const QStringList& coreDefectColors() {
    // 与 ui/infer_palette.cpp 的 DEFECT_COLORS 逐字一致（Web 端 src/utils/defect.js）。
    static const QStringList colors = {
        QStringLiteral("#f56c6c"), QStringLiteral("#e6a23c"), QStringLiteral("#67c23a"),
        QStringLiteral("#409eff"), QStringLiteral("#b37feb"), QStringLiteral("#36cfc9"),
        QStringLiteral("#9254de"), QStringLiteral("#ff9c6e")};
    return colors;
}

QString Detection::color() const {
    const QStringList& palette = coreDefectColors();
    // labelId 是 1-based；越界时用取模把负数也拉回有效区间。
    int index = (labelId - 1) % int(palette.size());
    if (index < 0) index += int(palette.size());
    return palette.at(index);
}

QString onnxRuntimeVersion() {
    return QString::fromLatin1(OrtGetApiBase()->GetVersionString());
}

QStringList availableProviders() {
    QStringList names;
    // C++ 封装（Ort::GetAvailableProviders）返回 vector<string>，
    // 比裸 C 接口少一次 strlen 遍历。
    for (const std::string& name : Ort::GetAvailableProviders())
        names << QString::fromStdString(name);
    return names;
}

struct OnnxDetector::Impl {
    /// ORT 的 Env 必须比所有 Session 活得久 —— 所以由 Impl 持有。
    std::unique_ptr<Ort::Env> env;
    std::unique_ptr<Ort::Session> session;
    /// 本次实际生效的 EP 名称（日志 / 自检要看「这台机器是不是真在用 GPU」）。
    QStringList providers;
    AaClipConfig config;
};

namespace {

/// 选出本次要用的 EP。
///
/// ⚠️ 不能返回 `name.toUtf8().constData()` —— 那是临时 QByteArray 的
///    指针，函数返回后立刻悬垂。
struct ProviderSet {
    QStringList names;   ///< 人类可读（日志 / 自检用）
};

/// 优先 GPU：装了 CUDA 版就用 CUDA，否则退回 CPU。Dml 预留（Windows）。
ProviderSet buildProviderSet() {
    ProviderSet set;
    const QStringList available = availableProviders();
    const QStringList wanted = {QStringLiteral("CUDAExecutionProvider"),
                                QStringLiteral("DmlExecutionProvider"),
                                QStringLiteral("CPUExecutionProvider")};
    for (const QString& name : wanted) {
        if (available.contains(name)) set.names.append(name);
    }
    if (set.names.isEmpty()) {
        // ORT 任何构建都至少有 CPU EP；这里兜底成显式指定，
        // 免得「可用列表为空」时 session 没有任何 EP。
        set.names.append(QStringLiteral("CPUExecutionProvider"));
    }
    return set;
}

/// 「追加」CPU 执行提供者 —— 函数体是空的，**故意的**。
///
/// ⚠️ ORT 的 C++ 头在版本间不一致：
///      1.20 的 onnxruntime_cxx_api.h 里 **没有**
///      SessionOptions::AppendExecutionProvider_CPU，1.29 又把它加回来了。
///      直接调用会让 1.20 编译失败。
///
///   而 CPU 本来就是 ORT 的默认 EP，并且默认作为其它 EP 的兜底
///   （除非显式设置 session.disable_cpu_ep_fallback=1），
///   所以「什么都不做」才是各版本都正确的写法。
///   将来若要恢复显式追加，必须先做特性检测（SFINAE / 版本宏），
///   不要再无条件调用。
void appendCpuProvider(Ort::SessionOptions& /*options*/) {}

/// 建 session 的公共逻辑，供 createSession 与 OnnxDetector 构造复用。
///
/// ⚠️ ORT 1.20+ 起 EP 通过 **SessionOptions::AppendExecutionProvider_***
///    追加，Session 构造函数不再接受 provider 列表。追加顺序即优先级，
///    未显式追加的 CPU 由 ORT 自动排在最后兜底（见 appendCpuProvider）。
///
/// ⚠️ CUDA / DML 的 append 只在对应的编译变体里存在。用宏保护，
///    否则 CPU 版链接期才报 undefined symbol（极难查）。
void configureSession(Ort::SessionOptions& options, const ProviderSet& providers) {
    // 只留 ERROR —— 与 Python 版 log_severity_level = 3 一致。
    options.SetLogSeverityLevel(3);
    // 串行执行：单进程顺序推理，并行度低一点更省内存。
    options.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
    options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);

    for (const QString& name : providers.names) {
        if (name == QLatin1String("CPUExecutionProvider")) {
            appendCpuProvider(options);
        } else if (name == QLatin1String("CUDAExecutionProvider")) {
#ifdef WELD_ORT_HAS_CUDA
            OrtCUDAProviderOptions cuda{};
            options.AppendExecutionProvider_CUDA(cuda);
#else
            // 没编 CUDA 就退回 CPU。**不要**静默忽略 —— 那样用户会以为
            // 自己在用 GPU，实际慢 5~10 倍却没有任何提示。
            appendCpuProvider(options);
#endif
        } else if (name == QLatin1String("DmlExecutionProvider")) {
#ifdef WELD_ORT_HAS_DML
            OrtDmlProviderOptions dml{};
            options.AppendExecutionProvider_DML(dml);
#else
            appendCpuProvider(options);
#endif
        } else {
            appendCpuProvider(options);
        }
    }
}

}  // namespace

QStringList createSession(const QString& onnxPath, int intraOpThreads) {
    if (!QFileInfo::exists(onnxPath)) {
        throw InferError(QStringLiteral("模型文件不存在：%1").arg(onnxPath));
    }

    static Ort::Env env(ORT_LOGGING_LEVEL_ERROR, "weldinspector");
    const ProviderSet providers = buildProviderSet();
    Ort::SessionOptions options;
    configureSession(options, providers);
    if (intraOpThreads > 0) options.SetIntraOpNumThreads(intraOpThreads);

    // 只为验证能否加载；真正的 session 在 OnnxDetector 里建。
    Ort::Session session(env, toOrtPath(onnxPath).c_str(), options);
    return providers.names;
}

OnnxDetector::OnnxDetector(const QString& onnxPath)
    : impl_(std::make_unique<Impl>()), onnxPath_(QFileInfo(onnxPath).absoluteFilePath()) {
    impl_->config = AaClipConfig::fromJson(readModelMetadata(onnxPath_));
    classNames_ = {impl_->config.className()};
    impl_->env = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_ERROR, "weldinspector");
    const auto providers = buildProviderSet();
    Ort::SessionOptions options;
    configureSession(options, providers);
    impl_->providers = providers.names;
    impl_->session = std::make_unique<Ort::Session>(*impl_->env, toOrtPath(onnxPath_).c_str(), options);
    auto& session = *impl_->session;
    Ort::AllocatorWithDefaultOptions allocator;
    if (session.GetInputCount()!=1 || session.GetOutputCount()!=2 ||
        std::string(session.GetInputNameAllocated(0,allocator).get())!="images")
        throw InferError(QStringLiteral("只支持 AA-CLIP 模型（images → anomaly_score / anomaly_map）"));
    // Keep TypeInfo alive while using its unowned TensorTypeAndShapeInfo view.
    auto inputType=session.GetInputTypeInfo(0);
    const auto inputInfo=inputType.GetTensorTypeAndShapeInfo();
    if(inputInfo.GetElementType()!=kTensorType || inputInfo.GetShape()!=std::vector<int64_t>{1,3,336,336})
        throw InferError(QStringLiteral("AA-CLIP 输入必须是 float32[1,3,336,336]"));
    QSet<QString> outputs;
    for(size_t i=0;i<session.GetOutputCount();++i) {
        const auto name=QString::fromUtf8(session.GetOutputNameAllocated(i,allocator).get());
        outputs.insert(name);
        auto type=session.GetOutputTypeInfo(i);
        auto info=type.GetTensorTypeAndShapeInfo();
        const auto expected=name==QStringLiteral("anomaly_score") ? std::vector<int64_t>{1} : std::vector<int64_t>{1,336,336};
        if(info.GetElementType()!=kTensorType || info.GetShape()!=expected)
            throw InferError(QStringLiteral("AA-CLIP 输出 %1 的类型或形状不受支持").arg(name));
    }
    if(outputs!=QSet<QString>{QStringLiteral("anomaly_score"),QStringLiteral("anomaly_map")})
        throw InferError(QStringLiteral("模型必须输出 anomaly_score 和 anomaly_map"));
}

OnnxDetector::~OnnxDetector() = default;
QString OnnxDetector::providers() const { return impl_->providers.join(QLatin1Char(',')); }
double OnnxDetector::imageThreshold() const { return impl_->config.imageThreshold; }
QString OnnxDetector::modelDescription() const {
    return impl_->config.pixelThreshold
        ? QStringLiteral("AA-CLIP：融合热力图定位（像素阈值 %1）；输入须为裁剪后的焊缝图像").arg(*impl_->config.pixelThreshold,0,'f',6)
        : QStringLiteral("AA-CLIP：未校准像素阈值，框表示异常窗口，需人工定位；输入须为裁剪后的焊缝图像");
}

struct OnnxDetector::WindowPrediction {
    double score=0.;
    QVector<float> heatmap;
    double inferenceMs=0.;
};

QVector<Detection> OnnxDetector::detect(const QImage& image, double threshold,
                                      const QHash<QString,int>& classIds) const {
    const auto normalized=impl_->config.percentileNormalize ? normalizeAaClipImage(image) : image;
    QVector<Detection> results;
    std::unique_ptr<AaClipHeatmapFusion> fusion;
    if(impl_->config.pixelThreshold) fusion=std::make_unique<AaClipHeatmapFusion>(normalized.size());
    double inferenceMs=0.;
    for(const auto& tile:aaClipTiles(normalized.size(),impl_->config.tiled)) {
        const auto batch=preprocessAaClip(normalized.copy(tile));
        const auto prediction=predictWindow(batch);
        inferenceMs+=prediction.inferenceMs;
        if(fusion) {
            // Every window contributes, including those below the image threshold.
            fusion->add(tile,batch,prediction.heatmap,prediction.score);
        } else {
            auto rows=aaClipRegions(prediction.score,prediction.heatmap,batch,impl_->config,threshold,classIds);
            for(auto& d:rows) {
                d.x1+=tile.x(); d.x2+=tile.x(); d.y1+=tile.y(); d.y2+=tile.y();
                results.append(d);
            }
        }
    }
    if(fusion) results=fusion->regions(impl_->config,threshold,classIds);
    std::stable_sort(results.begin(),results.end(),[](const Detection& a,const Detection& b){return a.confidence>b.confidence;});
    for(auto& row:results)row.inferenceMs=inferenceMs;
    return results;
}

QVector<Detection> OnnxDetector::detect(const PreprocessResult& batch, double threshold,
                                      const QHash<QString,int>& classIds) const {
    const auto prediction=predictWindow(batch);
    auto rows=aaClipRegions(prediction.score,prediction.heatmap,batch,impl_->config,threshold,classIds);
    for(auto& row:rows)row.inferenceMs=prediction.inferenceMs;
    return rows;
}

OnnxDetector::WindowPrediction OnnxDetector::predictWindow(const PreprocessResult& batch) const {
    if(!batch.aaClip || batch.canvasH!=336 || batch.canvasW!=336 ||
       batch.images.size()!=3*336*336*int(sizeof(float)))
        throw InferError(QStringLiteral("AA-CLIP 需要 CLIP 标准化后的 336×336 输入，请使用图像推理入口"));
    Ort::MemoryInfo memory=Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,OrtMemTypeDefault);
    const int64_t shape[]={1,3,336,336};
    auto tensor=Ort::Value::CreateTensor<float>(memory,const_cast<float*>(batch.data()),3*336*336,shape,4);
    const char* inputNames[]={"images"};
    const char* outputNames[]={"anomaly_score","anomaly_map"};
    const auto start=std::chrono::steady_clock::now();
    auto values=impl_->session->Run(Ort::RunOptions{nullptr},inputNames,&tensor,1,outputNames,2);
    if(values.size()!=2 || !values[0].IsTensor() || !values[1].IsTensor() ||
       values[0].GetTensorTypeAndShapeInfo().GetElementCount()!=1 ||
       values[1].GetTensorTypeAndShapeInfo().GetElementCount()!=336*336)
        throw InferError(QStringLiteral("AA-CLIP 推理结果形状异常"));
    const auto* heat=values[1].GetTensorData<float>();
    const double elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    return {values[0].GetTensorData<float>()[0],QVector<float>(heat,heat+336*336),elapsed};
}

} // namespace weld
