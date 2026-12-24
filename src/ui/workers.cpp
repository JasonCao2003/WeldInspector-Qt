#include "ui/workers.h"
#include "core/weld_locator.h"

#include <QFile>
#include <QFileInfo>

#include "app/logging.h"

namespace weld {
namespace {

constexpr const char* kLogger = "weldinspector.ui.workers";

}

DetectWorker::DetectWorker(OnnxDetector* detector,
                           QVector<DetectJob> jobs, double confThreshold,
                           QHash<QString, int> classIdMap, QObject* parent)
    : QObject(parent),
      m_detector(detector),
      m_jobs(std::move(jobs)),
      m_conf(confThreshold),
      m_classIdMap(std::move(classIdMap)) {}

DetectWorker::~DetectWorker() = default;

void DetectWorker::cancel() {
    m_cancelled.store(true, std::memory_order_relaxed);
}

bool DetectWorker::isCancelled() const {
    return m_cancelled.load(std::memory_order_relaxed);
}

// ❗ 读取任务文件并解码为 QImage 和元数据，按配置先定位焊缝再检测，或直接对输入影像运行缺陷模型。
QVector<Detection> DetectWorker::processOne(const DetectJob& job, DecodedImage* decodedOut) {
    if (m_detector == nullptr) {
        throw InferError(QStringLiteral("推理器为空"));
    }

    QFile file(job.path);
    if (!file.open(QIODevice::ReadOnly)) {
        throw DecodeError(QStringLiteral("读取失败：%1（%2）").arg(job.path, file.errorString()));
    }
    const QByteArray bytes = file.readAll();

    *decodedOut = decodeImage(bytes, job.fileName);
    if (!locatorPath_.isEmpty()) {
        if (!locator_) locator_=std::make_unique<WeldLocator>(locatorPath_);
        return locator_->detect(decodedOut->image,*m_detector,m_conf,m_classIdMap);
    }
    return m_detector->detect(decodedOut->image, m_conf, m_classIdMap);
}

// ❗ 在后台依次执行队列任务，将 image_id、检测框、解码影像和元数据发回界面线程，并报告单张失败或取消。
void DetectWorker::run() {
    const int total = m_jobs.size();
    int ok = 0;
    int failed = 0;
    int defectTotal = 0;

    try {
        for (int index = 0; index < total; ++index) {
            if (isCancelled()) break;

            const DetectJob& job = m_jobs.at(index);
            const QString fileName = job.fileName;

            emit itemStarted(index, total, fileName);
            const double started = nowMs();

            DecodedImage decoded;
            QVector<Detection> detections;
            try {
                detections = processOne(job, &decoded);
            } catch (const DecodeError& error) {
                ++failed;
                Logger::instance().app(QStringLiteral("WARNING"), QString::fromLatin1(kLogger),
                                       QStringLiteral("解码/读取失败 文件=%1 原因=%2")
                                           .arg(fileName, error.message()));
                emit itemFailed(index, fileName, error.message(), nowMs() - started);
                continue;
            } catch (const InferError& error) {
                ++failed;
                Logger::instance().app(QStringLiteral("ERROR"), QString::fromLatin1(kLogger),
                                       QStringLiteral("检测异常 文件=%1 原因=%2")
                                           .arg(fileName, describe(error)));
                emit itemFailed(index, fileName, describe(error), nowMs() - started);
                continue;
            } catch (const std::exception& error) {
                ++failed;
                Logger::instance().app(QStringLiteral("ERROR"), QString::fromLatin1(kLogger),
                                       QStringLiteral("检测异常 文件=%1 原因=%2")
                                           .arg(fileName, describe(error)));
                emit itemFailed(index, fileName, describe(error), nowMs() - started);
                continue;
            } catch (...) {
                ++failed;
                const QString reason = QStringLiteral("未知异常");
                Logger::instance().app(QStringLiteral("ERROR"), QString::fromLatin1(kLogger),
                                       QStringLiteral("检测异常 文件=%1 原因=%2")
                                           .arg(fileName, reason));
                emit itemFailed(index, fileName, reason, nowMs() - started);
                continue;
            }

            ++ok;
            defectTotal += detections.size();
            emit itemDone(index, job.imageId, detections, decoded.image, decoded.fileType,
                          decoded.metadata, nowMs() - started);
        }
    } catch (...) {
        const QString message = describeInAny();
        emit fatal(message);
        Logger::instance().app(QStringLiteral("ERROR"), QString::fromLatin1(kLogger),
                               QStringLiteral("检测线程整体失败：%1").arg(message));
    }

    emit allDone(ok, failed, defectTotal);
}

QString DetectWorker::describe(const DecodeError& error) {
    return error.message();
}

QString DetectWorker::describe(const InferError& error) {
    return QStringLiteral("InferError: %1").arg(error.message());
}

QString DetectWorker::describe(const std::exception& error) {
    const char* what = error.what();
    return QStringLiteral("Exception: %1")
        .arg(QString::fromUtf8(what != nullptr ? what : "未知异常"));
}

QString DetectWorker::describeInAny() {
    return QStringLiteral("未知异常：检测线程整体失败");
}

QVector<QVariantMap> detectionsToRows(const QVector<Detection>& detections) {
    QVector<QVariantMap> rows;
    rows.reserve(detections.size());
    for (const Detection& d : detections) {
        QVariantMap row;
        row.insert(QStringLiteral("class_name"), d.className);
        row.insert(QStringLiteral("confidence"), d.confidence);
        row.insert(QStringLiteral("x_min"), d.x1);
        row.insert(QStringLiteral("y_min"), d.y1);
        row.insert(QStringLiteral("x_max"), d.x2);
        row.insert(QStringLiteral("y_max"), d.y2);
        row.insert(QStringLiteral("defect_area"), d.area);
        row.insert(QStringLiteral("inference_ms"), d.inferenceMs);
        rows.append(row);
    }
    return rows;
}

QImage loadPreview(const QString& path) {
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        Logger::instance().app(QStringLiteral("DEBUG"), QString::fromLatin1(kLogger),
                               QStringLiteral("展示图不存在：%1").arg(path));
        return QImage();
    }

    QImage image(path);
    if (image.isNull()) {
        Logger::instance().app(QStringLiteral("DEBUG"), QString::fromLatin1(kLogger),
                               QStringLiteral("展示图读取失败：%1").arg(path));
        return QImage();
    }

    if (image.format() != QImage::Format_RGB888) {
        image = image.convertToFormat(QImage::Format_RGB888);
    }
    return image;
}

}
