// 后台推理线程。
//
// 对应 Python 版 weldinspector/ui/workers.py。
//
// 单进程顺序推理，没有任务队列 —— 提交一批图就按顺序跑，逐张回报进度。
// 放在线程里是为了不卡住界面；单条推理链路本身是串行的，所以不需要线程池。
//
// ⚠️ **本类里绝对不能创建任何 QWidget**。QWidget 只能在 GUI 线程创建和
//    使用，这里只做「解码 → 预处理 → 推理」。画框、存展示图都在主线程做。
//
// ⚠️ 取消标志用 std::atomic_bool：cancel() 由 GUI 线程调用，run() 在工作
//    线程读，普通 bool 是数据竞争（Python 版靠 GIL 侥幸没出问题，C++ 不行）。
#pragma once

#include <QHash>
#include <QImage>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QThread>
#include <QVariantMap>
#include <QVector>

#include <atomic>
#include <exception>

#include "core/decode.h"
#include "core/infer.h"
#include "core/preprocess.h"

namespace weld {

/// 队列里的一项。字段名与 Python 版 job dict 的 key 一一对应。
struct DetectJob {
    qint64 imageId = 0;   ///< 对应 image 表主键
    QString path;         ///< 磁盘上的绝对路径
    QString fileName;     ///< 只用于显示与日志
    QString status;       ///< 预留：排队 / 成功 / 失败，由主线程维护
};

/// 顺序处理一批图片，逐张发信号。
///
/// 典型用法（worker 必须是 QObject，moveToThread 后再调 run）：
/// ```cpp
/// auto* worker = new DetectWorker(&detector, jobs, detector.imageThreshold(), classIdMap);
/// worker->moveToThread(thread);
/// connect(thread, &QThread::started, worker, &DetectWorker::run);
/// thread->start();
/// ```
class DetectWorker : public QObject {
    Q_OBJECT

public:
    /// @param detector    推理器。**不持有**，必须比本 worker 活得久
    ///                    （通常由页面/窗口持有，检测期间不重建模型）。
    /// @param jobs        本批任务。构造后不再变化。
    /// @param classIdMap  类别名 -> 1-based class_id；空则 detector 自己退化。
    explicit DetectWorker(OnnxDetector* detector,
                          QVector<DetectJob> jobs, double confThreshold,
                          QHash<QString, int> classIdMap = QHash<QString, int>(),
                          QObject* parent = nullptr);
    ~DetectWorker() override;
    void setLocatorPath(const QString& path) { locatorPath_ = path; }

    // -- 线程控制 --------------------------------------------------------

    /// 主线程调用：置取消标志，**不**阻塞。当前这张图会跑完再退出循环。
    ///
    /// 故意不做「立刻中断」：ONNX 的一次 Run 是不可打断的，强行 terminate
    /// 会让 detect.log 少一条记录，比多等几百毫秒更难查。
    void cancel();

    bool isCancelled() const;

    /// 工作线程体：把 run() 挂到 QThread::started 或用 invokeMethod。
    void run();

    // -- 任务信息 --------------------------------------------------------

    int jobCount() const { return m_jobs.size(); }
    const QVector<DetectJob>& jobs() const { return m_jobs; }
    double confThreshold() const { return m_conf; }

signals:
    /// 一张图开始处理（含总张数，好让进度条能算百分比）。
    void itemStarted(int index, int total, const QString& fileName);

    /// 一张图处理成功。
    ///
    /// ⚠️ **QImage / QVector / QVariantMap 全部按值传**。这三个是隐式共享的
    ///    引用计数类型，按值传递只加一个原子计数，代价可忽略；而按 const&
    ///    传进 queued 连接，槽函数回到时形参可能已是悬垂引用 —— 信号参数
    ///    的生命周期只有 emit 那一行。主线程拿 decodedImage 去存展示图/画框，
    ///    **不要**在 worker 线程里对它做任何绘制。
    void itemDone(int index, qint64 imageId, QVector<Detection> detections, QImage decodedImage,
                  QString fileType, QVariantMap metadata, double elapsedMs);

    /// 一张图失败。elapsedMs 让主线程记检测日志时不必自己测时间。
    void itemFailed(int index, const QString& fileName, const QString& reason, double elapsedMs);

    /// 整批结束。defectTotal 是成功图上的缺陷总数（不含失败图上的）。
    void allDone(int ok, int failed, int defectTotal);

    /// 线程整体失败（模型没起来等），随后**仍会**发 allDone。
    void fatal(const QString& message);

private:
    /// 处理单张图。读文件/解码失败抛 DecodeError，推理失败抛 InferError
    /// —— 与 Python 版「decode / preprocess / detect 在同一个 try 里」一致，
    /// 这样 run() 里两条 except 子句的分工和 Python 完全一致。
    ///
    /// @param decodedOut 解码结果原样带出去（主线程要拿 image 存展示图、
    ///                   要拿 metadata 写 DICOM 标签）。
    /// @return 检测列表。
    QVector<Detection> processOne(const DetectJob& job, DecodedImage* decodedOut);

    /// 把异常格式化成 Python 版 `f"{type(exc).__name__}: {exc}"` 的形状。
    ///
    /// C++ 没有「异常类型名」这回事，所以已知类型手工拼名字，
    /// 其它退化成 std::exception（typeid 名字在 MSVC 下带 class 前缀，
    /// 这里刻意不暴露 typeid —— 名字带命名空间反而更难读）。
    static QString describe(const DecodeError& error);
    static QString describe(const InferError& error);
    static QString describe(const std::exception& error);

    /// catch(...) 里拿不到异常对象，只能给笼统描述（真正的信息在
    /// installCrashHandlers 装的那个 handler 里）。
    static QString describeInAny();

    QString locatorPath_;
    std::unique_ptr<class WeldLocator> locator_;
    OnnxDetector* m_detector = nullptr;   ///< 不持有
    QVector<DetectJob> m_jobs;
    double m_conf = 0.25;
    QHash<QString, int> m_classIdMap;
    std::atomic_bool m_cancelled{false};   ///< 见文件头：跨线程读写的硬要求
};

/// 把 Detection 列表转成可直接塞进数据库的键值行（QVariantMap）。
///
/// 键名与 Python 版 detections_to_rows 完全一致（snake_case），
/// 因为入库/导出/SQL 都按这些列名写死了。
QVector<QVariantMap> detectionsToRows(const QVector<Detection>& detections);

/// 读展示图；读不到返回**空 QImage**而不是抛异常。
///
/// ⚠️ 列表刷新时一张图坏掉不该让整个列表崩 —— 调用方只要 `if (img.isNull())`
///    就跳过即可。同 Python 版 load_preview 返回 None 的约定。
QImage loadPreview(const QString& path);

}  // namespace weld

// queued 连接需要这两个类型可被 QMetaType 构造。
// QImage / QVariantMap / QString / int / double / qint64 Qt 已内置。
//
// ⚠️ Q_DECLARE_METATYPE 必须在**全局命名空间**（生成的 QMetaTypeId 特化
//    得让 Qt 在全局找得到）。所以这里用 `QVector<weld::Detection>` 而不是
//    `weld::QVector<...>` —— QVector 是全局的别名模板，不能加命名空间前缀。
Q_DECLARE_METATYPE(weld::Detection)
Q_DECLARE_METATYPE(QVector<weld::Detection>)
