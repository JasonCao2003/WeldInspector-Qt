#include "core/infer.h"
#include "core/aaclip.h"

#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <onnxruntime_c_api.h>
#include <cpu_provider_factory.h>
#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>

namespace weld {
namespace {

constexpr ONNXTensorElementDataType kTensorType = ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT;

// Ort::Session 的模型路径参数类型是 ORTCHAR_T：Windows 上是 wchar_t、
std::basic_string<ORTCHAR_T> toOrtPath(const QString& path) {
#ifdef _WIN32
    return path.toStdWString();
#else
    return path.toUtf8().toStdString();
#endif
}

}

const QStringList& coreDefectColors() {
    static const QStringList colors = {
        QStringLiteral("#f56c6c"), QStringLiteral("#e6a23c"), QStringLiteral("#67c23a"),
        QStringLiteral("#409eff"), QStringLiteral("#b37feb"), QStringLiteral("#36cfc9"),
        QStringLiteral("#9254de"), QStringLiteral("#ff9c6e")};
    return colors;
}

QString Detection::color() const {
    const QStringList& palette = coreDefectColors();
    int index = (labelId - 1) % int(palette.size());
    if (index < 0) index += int(palette.size());
    return palette.at(index);
}

QString onnxRuntimeVersion() {
    return QString::fromLatin1(OrtGetApiBase()->GetVersionString());
}

QStringList availableProviders() {
    QStringList names;
    for (const std::string& name : Ort::GetAvailableProviders())
        names << QString::fromStdString(name);
    return names;
}

struct OnnxDetector::Impl {
    std::unique_ptr<Ort::Env> env;
    std::unique_ptr<Ort::Session> session;
    QStringList providers;
    ModelConfig model;
    int heightRank = -1, widthRank = -1;
};

namespace {

struct ProviderSet {
    QStringList names;
};

// 优先 GPU：装了 CUDA 版就用 CUDA，否则退回 CPU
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
        set.names.append(QStringLiteral("CPUExecutionProvider"));
    }
    return set;
}

// 「追加」CPU 执行提供者 —— 函数体是空的，故意的
void appendCpuProvider(Ort::SessionOptions&  ) {}

// 建 session 的公共逻辑，供 createSession 与 OnnxDetector 构造复用
void configureSession(Ort::SessionOptions& options, const ProviderSet& providers) {
    options.SetLogSeverityLevel(3);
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

}

QStringList createSession(const QString& onnxPath, int intraOpThreads) {
    if (!QFileInfo::exists(onnxPath)) {
        throw InferError(QStringLiteral("模型文件不存在：%1").arg(onnxPath));
    }

    static Ort::Env env(ORT_LOGGING_LEVEL_ERROR, "weldinspector");
    const ProviderSet providers = buildProviderSet();
    Ort::SessionOptions options;
    configureSession(options, providers);
    if (intraOpThreads > 0) options.SetIntraOpNumThreads(intraOpThreads);

    Ort::Session session(env, toOrtPath(onnxPath).c_str(), options);
    return providers.names;
}

OnnxDetector::OnnxDetector(const QString& onnxPath)
    : impl_(std::make_unique<Impl>()), onnxPath_(QFileInfo(onnxPath).absoluteFilePath()) {
    impl_->model = ModelConfig::fromJson(readModelMetadata(onnxPath_));
    classNames_ = impl_->model.classes;
    impl_->env = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_ERROR, "weldinspector");
    const auto providers = buildProviderSet();
    Ort::SessionOptions options;
    configureSession(options, providers);
    impl_->providers = providers.names;
    impl_->session = std::make_unique<Ort::Session>(*impl_->env, toOrtPath(onnxPath_).c_str(), options);
    auto& session = *impl_->session;
    Ort::AllocatorWithDefaultOptions allocator;
    if (!impl_->model.clip) {
        bool images = false;
        for (size_t i=0; i<session.GetInputCount(); ++i) {
            const std::string name = session.GetInputNameAllocated(i, allocator).get();
            auto type = session.GetInputTypeInfo(i);
            auto info = type.GetTensorTypeAndShapeInfo();
            auto shape = info.GetShape();
            if (name=="images" && info.GetElementType()==kTensorType && shape.size()==4 &&
                (shape[0]==1 || shape[0]<0) && shape[1]==3 && shape[2]<0 && shape[3]<0) {
                images = true;
            } else if ((name=="img_h" || name=="img_w") &&
                       info.GetElementType()==ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64 &&
                       (shape.empty() || (shape.size()==1 && shape[0]<=1))) {
                (name=="img_h" ? impl_->heightRank : impl_->widthRank) = int(shape.size());
            } else {
                throw InferError(QStringLiteral("Faster R-CNN 输入不兼容：%1").arg(QString::fromStdString(name)));
            }
        }
        if (!images || (impl_->heightRank<0)!=(impl_->widthRank<0))
            throw InferError(QStringLiteral("Faster R-CNN 需要动态尺寸 images 和可选的 img_h、img_w 对"));
        QSet<QString> required{"boxes","labels","scores"};
        for (size_t i=0; i<session.GetOutputCount(); ++i) {
            const auto name = QString::fromUtf8(session.GetOutputNameAllocated(i, allocator).get());
            auto type = session.GetOutputTypeInfo(i);
            auto info = type.GetTensorTypeAndShapeInfo();
            auto shape = info.GetShape();
            if (!required.remove(name) ||
                info.GetElementType()!=(name=="labels" ? ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64 : kTensorType) ||
                (name=="boxes" ? (shape.size()!=2 || (shape[1]>=0 && shape[1]!=4)) : shape.size()!=1))
                throw InferError(QStringLiteral("Faster R-CNN 输出不兼容：%1").arg(name));
        }
        if (!required.isEmpty())
            throw InferError(QStringLiteral("Faster R-CNN 需要 boxes、labels、scores 输出"));
        return;
    }
    if (session.GetInputCount()!=1 || session.GetOutputCount()!=2 ||
        std::string(session.GetInputNameAllocated(0,allocator).get())!="images")
        throw InferError(QStringLiteral("只支持 AA-CLIP 模型（images → anomaly_score / anomaly_map）"));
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
double OnnxDetector::imageThreshold() const { return impl_->model.threshold(); }
QString OnnxDetector::modelDescription() const {
    if (!impl_->model.clip) return QStringLiteral("Faster R-CNN：%1 类缺陷，置信度阈值 %2").arg(classNames_.size()).arg(imageThreshold());
    return impl_->model.clip->pixelThreshold
        ? QStringLiteral("AA-CLIP：融合热力图定位（像素阈值 %1）").arg(*impl_->model.clip->pixelThreshold,0,'f',6)
        : QStringLiteral("AA-CLIP：未校准像素阈值，框表示异常窗口，需人工定位");
}

struct OnnxDetector::WindowPrediction {
    double score=0.;
    QVector<float> heatmap;
    double inferenceMs=0.;
};

// ❗ 图像推理入口，目标检测按模型所需格式预处理，AA-CLIP 按配置分块和融合热图，统一返回输入影像坐标。
QVector<Detection> OnnxDetector::detect(const QImage& image, double threshold,
                                      const QHash<QString,int>& classIds) const {
    if (!impl_->model.clip) return detect(DetectorPreprocess().process(image), threshold, classIds);
    const auto normalized=impl_->model.clip->percentileNormalize ? normalizeAaClipImage(image) : image;
    QVector<Detection> results;
    std::unique_ptr<AaClipHeatmapFusion> fusion;
    if(impl_->model.clip->pixelThreshold) fusion=std::make_unique<AaClipHeatmapFusion>(normalized.size());
    double inferenceMs=0.;
    for(const auto& tile:aaClipTiles(normalized.size(),impl_->model.clip->tiled)) {
        const auto batch=preprocessAaClip(normalized.copy(tile));
        const auto prediction=predictWindow(batch);
        inferenceMs+=prediction.inferenceMs;
        if(fusion) {
            fusion->add(tile,batch,prediction.heatmap,prediction.score);
        } else {
            auto rows=aaClipRegions(prediction.score,prediction.heatmap,batch,*impl_->model.clip,threshold,classIds);
            for(auto& d:rows) {
                d.x1+=tile.x(); d.x2+=tile.x(); d.y1+=tile.y(); d.y2+=tile.y();
                results.append(d);
            }
        }
    }
    if(fusion) results=fusion->regions(*impl_->model.clip,threshold,classIds);
    std::stable_sort(results.begin(),results.end(),[](const Detection& a,const Detection& b){return a.confidence>b.confidence;});
    for(auto& row:results)row.inferenceMs=inferenceMs;
    return results;
}

// ❗ 接收预处理结果和预设或调用方阈值，分派到目标检测或 AA-CLIP 单窗口推理。
QVector<Detection> OnnxDetector::detect(const PreprocessResult& batch, double threshold,
                                      const QHash<QString,int>& classIds) const {
    if (!impl_->model.clip) return detectFaster(batch, threshold<0 ? imageThreshold() : threshold, classIds);
    const auto prediction=predictWindow(batch);
    auto rows=aaClipRegions(prediction.score,prediction.heatmap,batch,*impl_->model.clip,threshold,classIds);
    for(auto& row:rows)row.inferenceMs=prediction.inferenceMs;
    return rows;
}

// ❗ 运行单个 AA-CLIP 窗口的 ONNX 推理，校验并返回异常分数、热图和耗时。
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

// ❗ 运行目标检测模型的 ONNX 会话，将模型输出解码为类别、置信度和原图框坐标。
QVector<Detection> OnnxDetector::detectFaster(const PreprocessResult& batch, double confThreshold,
                                       const QHash<QString, int>& classIdMap) const {
    if (!impl_ || !impl_->session) {
        throw InferError(QStringLiteral("模型未加载"));
    }
    Ort::Session& session = *impl_->session;
    if (batch.aaClip || batch.imgH<=0 || batch.imgW<=0 || batch.images.size()!=batch.tensorBytes)
        throw InferError(QStringLiteral("无效的 Faster R-CNN 输入"));
    Ort::MemoryInfo memoryInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

    std::vector<Ort::Value> inputs;
    std::vector<const char*> inputNames;

    const int64_t shape[4] = {1, 3, batch.canvasH, batch.canvasW};
    inputs.push_back(Ort::Value::CreateTensor<float>(memoryInfo,
                                                    const_cast<float*>(batch.data()),
                                                    size_t(batch.tensorBytes / sizeof(float)),
                                                    shape, 4));
    inputNames.push_back("images");

    const int64_t one = 1;
    int64_t h = batch.imgH, w = batch.imgW;
    if (impl_->heightRank >= 0) {
        inputs.push_back(Ort::Value::CreateTensor<int64_t>(memoryInfo, &h, 1, &one, impl_->heightRank));
        inputs.push_back(Ort::Value::CreateTensor<int64_t>(memoryInfo, &w, 1, &one, impl_->widthRank));
        inputNames.push_back("img_h");
        inputNames.push_back("img_w");
    }
    const char* outputNames[3] = {"boxes", "labels", "scores"};

    auto runStart = std::chrono::steady_clock::now();
    auto outputs = session.Run(Ort::RunOptions{nullptr}, inputNames.data(), inputs.data(),
                               inputs.size(), outputNames, 3);
    const double elapsedMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - runStart)
            .count();

    if (outputs.size() < 3) {
        throw InferError(QStringLiteral("ONNX 输出个数异常：期望 3（boxes/labels/scores），"
                                        "实际 %1")
                             .arg(int(outputs.size())));
    }

    const float* boxes = outputs[0].GetTensorData<float>();
    const int64_t* labels = outputs[1].GetTensorData<int64_t>();
    const float* scores = outputs[2].GetTensorData<float>();

    const size_t boxCount = outputs[0].GetTensorTypeAndShapeInfo().GetElementCount();
    const size_t labelCount = outputs[1].GetTensorTypeAndShapeInfo().GetElementCount();
    const size_t scoreCount = outputs[2].GetTensorTypeAndShapeInfo().GetElementCount();
    if (boxCount != 4*labelCount || labelCount != scoreCount ||
        outputs[0].GetTensorTypeAndShapeInfo().GetShape()[1]!=4)
        throw InferError(QStringLiteral("Faster R-CNN 输出数量不一致"));
    const size_t count = labelCount;

    const double scaleX = batch.scaleX();
    const double scaleY = batch.scaleY();

    QVector<Detection> detections;
    detections.reserve(int(count));
    for (size_t i = 0; i < count; ++i) {
        const double score = double(scores[i]);
        if (!std::isfinite(score) || score < confThreshold) continue;

        const int labelId = int(labels[i]);
        QString name;
        if (labelId >= 1 && labelId <= int(classNames_.size()))
            name = classNames_.at(labelId - 1);
        else
            name = QStringLiteral("class_%1").arg(labelId - 1);

        double x1 = std::clamp(double(boxes[i * 4 + 0]) * scaleX, 0.0, double(batch.origWidth));
        double y1 = std::clamp(double(boxes[i * 4 + 1]) * scaleY, 0.0, double(batch.origHeight));
        double x2 = std::clamp(double(boxes[i * 4 + 2]) * scaleX, 0.0, double(batch.origWidth));
        double y2 = std::clamp(double(boxes[i * 4 + 3]) * scaleY, 0.0, double(batch.origHeight));

        if (!(x2>x1 && y2>y1)) continue;
        Detection detection;
        detection.classId = classIdMap.value(name, labelId);
        detection.className = name;
        detection.labelId = labelId;
        detection.confidence = score;
        detection.x1 = x1;
        detection.y1 = y1;
        detection.x2 = x2;
        detection.y2 = y2;
        detection.width = x2 - x1;
        detection.height = y2 - y1;
        detection.area = detection.width * detection.height;
        detection.inferenceMs = elapsedMs;
        detections.append(detection);
    }

    std::stable_sort(detections.begin(), detections.end(),
                     [](const Detection& a, const Detection& b) {
                         return a.confidence > b.confidence;
                     });
    return detections;
}

}
