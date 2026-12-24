#include "ui/review/ReviewImageLoader.h"

#include <QFutureWatcher>
#include <QImageReader>
#include <QThread>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentRun>

#include <cmath>

#include "app/logging.h"
#include "ui/workers.h"

namespace weld {
namespace {

constexpr const char* kLogger = "weldinspector.ui.reviewloader";

constexpr int kDrainIntervalMs = 20;

}

ReviewImageLoader::ReviewImageLoader(QObject* parent) : QObject(parent) {}

ReviewImageLoader::~ReviewImageLoader() { waitForFinished(); }

void ReviewImageLoader::load(qint64 imageId, const QString& originalPath,
                             const QString& previewPath) {
    const qint64 token = nextToken_.fetch_add(1) + 1;
    activeToken_.store(token);

    QPixmap placeholder;
    if (!previewPath.isEmpty()) {
        placeholder = loadPlaceholder(previewPath);
    } else if (!originalPath.isEmpty()) {
        placeholder = QPixmap::fromImage(loadPreview(originalPath));
    }
    if (placeholder.isNull() && originalPath.isEmpty()) {
        emit loadFailed(imageId, QStringLiteral("既无预览图也无原图，无法复核"));
        return;
    }
    emit placeholderReady(imageId, placeholder);

    if (originalPath.isEmpty()) {
        bool lossy = false;
        const dr::ImageData promoted = dr::ImageData::fromQImage(placeholder.toImage(), &lossy);
        if (promoted.isNull()) {
            emit rawReady(imageId, {}, {}, {}, 0, 0,
                          QStringLiteral("预览图抬升为 16bit 失败"));
            return;
        }
        emit rawReady(imageId, promoted, dr::PixelSpacing::fallbackDefault(), {}, 0, 0,
                      QStringLiteral("仅预览图（8bit 有损），窗宽窗位与黑度不可信"));
        return;
    }

    busy_.store(true);
    const QString path = originalPath;
    auto* watcher = new RawFutureWatcher(this);
    pendingWatchers_.append(watcher);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, token, imageId] {
        const dr::io::RawImage result = watcher->result();
        pendingWatchers_.removeAll(watcher);
        watcher->deleteLater();
        busy_.store(false);

        if (token != activeToken_.load()) {
            Logger::instance().app(
                QStringLiteral("DEBUG"), QString::fromLatin1(kLogger),
                QStringLiteral("丢弃过期解码结果 image=%1").arg(imageId));
            return;
        }

        if (!result.ok()) {
            emit rawReady(imageId, {}, {}, {}, 0, 0,
                          QStringLiteral("原图解码失败：%1").arg(result.error));
            return;
        }

        Logger::instance().app(
            QStringLiteral("INFO"), QString::fromLatin1(kLogger),
            QStringLiteral("16bit 原图就绪 image=%1 %2×%3 间距=%4")
                .arg(imageId)
                .arg(result.image.width())
                .arg(result.image.height())
                .arg(result.spacing.isCalibrated() ? result.spacing.toDicomString()
                                                   : QStringLiteral("未标定")));
        const int windowWidth = result.windowWidth.has_value()
                                    ? int(std::lround(*result.windowWidth))
                                    : 0;
        const int windowLevel = result.windowLevel.has_value()
                                    ? int(std::lround(*result.windowLevel))
                                    : 0;
        emit rawReady(imageId, result.image, result.spacing, result.tags,
                      windowWidth, windowLevel, QString());
    });

    watcher->setFuture(QtConcurrent::run([path] { return dr::io::decodeRaw(path); }));
}

void ReviewImageLoader::cancel() {
    activeToken_.store(nextToken_.fetch_add(1) + 1);
}

void ReviewImageLoader::waitForFinished() {
    activeToken_.store(nextToken_.fetch_add(1) + 1);

    const QList<RawFutureWatcher*> watchers = pendingWatchers_;
    for (RawFutureWatcher* watcher : watchers) {
        watcher->disconnect(this);
    }

    for (RawFutureWatcher* watcher : watchers) {
        if (!watcher->isFinished()) watcher->waitForFinished();
    }
    pendingWatchers_.clear();

    busy_.store(false);
}

QPixmap ReviewImageLoader::loadPlaceholder(const QString& path) const {
    if (path.isEmpty()) return {};
    const QImage image = loadPreview(path);
    if (image.isNull()) return {};
    return QPixmap::fromImage(image);
}

}