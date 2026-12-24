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

struct DetectJob {
    qint64 imageId = 0;
    QString path;
    QString fileName;
    QString status;
};

class DetectWorker : public QObject {
    Q_OBJECT

public:
    explicit DetectWorker(OnnxDetector* detector,
                          QVector<DetectJob> jobs, double confThreshold,
                          QHash<QString, int> classIdMap = QHash<QString, int>(),
                          QObject* parent = nullptr);
    ~DetectWorker() override;
    void setLocatorPath(const QString& path) { locatorPath_ = path; }


    // 主线程调用：置取消标志，不阻塞
    void cancel();

    bool isCancelled() const;

    // 工作线程体：把 run() 挂到 QThread::started 或用 invokeMethod
    void run();


    int jobCount() const { return m_jobs.size(); }
    const QVector<DetectJob>& jobs() const { return m_jobs; }
    double confThreshold() const { return m_conf; }

signals:
    // 一张图开始处理（含总张数，好让进度条能算百分比）
    void itemStarted(int index, int total, const QString& fileName);

    // 一张图处理成功
    void itemDone(int index, qint64 imageId, QVector<Detection> detections, QImage decodedImage,
                  QString fileType, QVariantMap metadata, double elapsedMs);

    // 一张图失败
    void itemFailed(int index, const QString& fileName, const QString& reason, double elapsedMs);

    // 整批结束
    void allDone(int ok, int failed, int defectTotal);

    // 线程整体失败（模型没起来等），随后仍会发 allDone
    void fatal(const QString& message);

private:
    // 处理单张图
    QVector<Detection> processOne(const DetectJob& job, DecodedImage* decodedOut);

    // 把异常格式化成 Python 版 f"{type(exc).__name__}: {exc}" 的形状
    static QString describe(const DecodeError& error);
    static QString describe(const InferError& error);
    static QString describe(const std::exception& error);

    // catch(...) 里拿不到异常对象，只能给笼统描述（真正的信息在
    static QString describeInAny();

    QString locatorPath_;
    std::unique_ptr<class WeldLocator> locator_;
    OnnxDetector* m_detector = nullptr;
    QVector<DetectJob> m_jobs;
    double m_conf = 0.25;
    QHash<QString, int> m_classIdMap;
    std::atomic_bool m_cancelled{false};
};

// 把 Detection 列表转成可直接塞进数据库的键值行（QVariantMap）
QVector<QVariantMap> detectionsToRows(const QVector<Detection>& detections);

// 读展示图；读不到返回空 QImage而不是抛异常
QImage loadPreview(const QString& path);

}

Q_DECLARE_METATYPE(weld::Detection)
Q_DECLARE_METATYPE(QVector<weld::Detection>)
