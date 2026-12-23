#include "ui/workers.h"
#include "core/weld_locator.h"

#include <QFile>
#include <QFileInfo>

#include "app/logging.h"

namespace weld {
namespace {

/// 与 Python 版 `logs.get_logger(__name__)` 对应。
constexpr const char* kLogger = "weldinspector.ui.workers";

}  // namespace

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

QVector<Detection> DetectWorker::processOne(const DetectJob& job, DecodedImage* decodedOut) {
    if (m_detector == nullptr) {
        // 正常流程不会走到这里（页面建 worker 时就传了）；留着是为了不给
        // nullptr 解引用。
        throw InferError(QStringLiteral("推理器为空"));
    }

    // Python: Path(job["path"]).read_bytes()。文件读不到属于「输入侧」问题，
    // 和 DecodeError 归到同一条 except 子句（Python 那边是 `except
    // (DecodeError, OSError)`）—— 这里用 DecodeError 承载，见文件头说明。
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
                // ⚠️ 与 Python 的 except 子句一一对应：DecodeError 记 WARNING
                //    且只带原因；其它异常记 ERROR 并带类型名。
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
                // Qt 自己的异常（几乎不抛，但 std::bad_alloc 之类会走这里）
                // 也不能让整批检测停在这里 —— 记一条，转成 itemFailed。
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
            // QImage 按值传：隐式共享，只加一个原子计数，跨线程安全。
            emit itemDone(index, job.imageId, detections, decoded.image, decoded.fileType,
                          decoded.metadata, nowMs() - started);
        }
    } catch (...) {
        // 循环本身（m_jobs.at() 越界之类）出问题：报 fatal，但**仍然**要走
        // 下面的 allDone —— 主线程在 allDone 里做收尾（存任务状态、关进度条、
        // 刷新列表），漏掉它界面就一直卡在「检测中」。
        const QString message = describeInAny();
        emit fatal(message);
        Logger::instance().app(QStringLiteral("ERROR"), QString::fromLatin1(kLogger),
                               QStringLiteral("检测线程整体失败：%1").arg(message));
    }

    emit allDone(ok, failed, defectTotal);
}

QString DetectWorker::describe(const DecodeError& error) {
    // 对齐 Python：`str(DecodeError)` 就是 message()，不带类型名。
    return error.message();
}

QString DetectWorker::describe(const InferError& error) {
    // Python 那边走通用分支，会带上异常类名；这里补上同样的前缀。
    return QStringLiteral("InferError: %1").arg(error.message());
}

QString DetectWorker::describe(const std::exception& error) {
    // what() 理论上能返回 nullptr（手写的异常类可以这么干），别直接 QString::fromUtf8。
    const char* what = error.what();
    return QStringLiteral("Exception: %1")
        .arg(QString::fromUtf8(what != nullptr ? what : "未知异常"));
}

QString DetectWorker::describeInAny() {
    // catch(...) 里拿不到异常对象，只能给一个笼统描述。真正的信息在
    // crash handler（installCrashHandlers）里。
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
    // ⚠️ 读不到返回空 QImage 而不是抛异常：列表刷新时一张图坏掉
    //    （原图被手动删了 / 预览写了一半）不该让整个列表崩掉。
    //    调用方 `if (img.isNull()) continue;` 即可。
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

    // 统一成 RGB888：推理路径上图的格式五花八门（PNG8/灰度/带 alpha），
    // 后面存展示图/画框都按 RGB 走。
    if (image.format() != QImage::Format_RGB888) {
        image = image.convertToFormat(QImage::Format_RGB888);
    }
    return image;
}

}  // namespace weld
