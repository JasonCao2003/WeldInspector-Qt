#include "ui/review/ReviewImageLoader.h"

#include <QFutureWatcher>
#include <QImageReader>
#include <QThread>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentRun>

#include <cmath>

#include "app/logging.h"
#include "ui/workers.h"  // loadPreview()

namespace weld {
namespace {

constexpr const char* kLogger = "weldinspector.ui.reviewloader";

/// 等待正在跑的解码结束时的轮询间隔。
constexpr int kDrainIntervalMs = 20;

}  // namespace

ReviewImageLoader::ReviewImageLoader(QObject* parent) : QObject(parent) {}

ReviewImageLoader::~ReviewImageLoader() { waitForFinished(); }

void ReviewImageLoader::load(qint64 imageId, const QString& originalPath,
                             const QString& previewPath) {
    // 作废上一个请求。老结果的 token 小于 activeToken_，回调时会被丢弃。
    const qint64 token = nextToken_.fetch_add(1) + 1;
    activeToken_.store(token);

    // -- 第一段：占位图（同步，几十毫秒）--------------------------------------
    QPixmap placeholder;
    if (!previewPath.isEmpty()) {
        placeholder = loadPlaceholder(previewPath);
    } else if (!originalPath.isEmpty()) {
        // 没有预览图（老数据 / 预览写失败）时退而求其次读原图的 QImage。
        placeholder = QPixmap::fromImage(loadPreview(originalPath));
    }
    if (placeholder.isNull() && originalPath.isEmpty()) {
        emit loadFailed(imageId, QStringLiteral("既无预览图也无原图，无法复核"));
        return;
    }
    emit placeholderReady(imageId, placeholder);

    // -- 第二段：16bit 原值（后台）--------------------------------------------
    if (originalPath.isEmpty()) {
        // 预览图是 8bit 的：直接把它抬到 16bit 当底图，**必须明确告知**
        // 用户这是有损数据 —— 否则 W/L 与黑度计会给出一个专业外观的错误数。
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

        // ⚠️ 作废检查：切图时旧解码会跑完，必须丢弃它的结果 ——
        //    否则会出现「显示了上一张图的底图 + 这一张图的缺陷框」。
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
        // 窗宽窗位：DICOM 标签是 DS（字符串小数），这里取整给画布；0 = 未带。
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
    // ⚠️ 只作废，不取消：GDCM 的 ImageReader 不可中断。
    //    activeToken_ 加一让所有在途结果失效即可。
    activeToken_.store(nextToken_.fetch_add(1) + 1);
}

void ReviewImageLoader::waitForFinished() {
    // ⚠️ 顺序必须是「先作废 + 断开，再等」，三件事缺一不可。
    //
    //    早先这里是「轮询 busy_ + processEvents」，本意是让 finished 信号
    //    有机会被处理掉、别堆到析构之后 —— 但效果**正相反**：
    //    processEvents 会当场派发 finished，回调一路跑进**已经开始析构**的
    //    ReviewPage 与它的父窗口 MainWindow（比如 MainWindow 的状态栏
    //    已经没了，而 statusMessage 的槽还挂着）。
    //    表现是关窗 / 切页时偶发 SIGSEGV，栈上是
    //    「~ReviewPage → ~ReviewImageLoader → rawReady → statusMessage
    //     → MainWindow 的 lambda」—— 看起来像状态栏的问题，其实是这里。
    //
    //    1) 作废令牌：万一还有别的路径能派发回调，它会自己丢掉结果；
    activeToken_.store(nextToken_.fetch_add(1) + 1);

    //    2) 断开连接：watcher 是本对象的子对象，但**连接**不会因为父对象
    //       析构而自动失效 —— 触发时仍会调到已析构的 this；
    const QList<RawFutureWatcher*> watchers = pendingWatchers_;
    for (RawFutureWatcher* watcher : watchers) {
        watcher->disconnect(this);
    }

    //    3) 等解码真的结束。不等的话后台线程会在进程退出时读一个
    //       已经被拆掉的文件句柄缓冲区。
    //       用 watcher->waitForFinished() 而不是轮询 busy_ —— 上面已经把
    //       lambda 断开了，busy_ 永远不会被置回 false，轮询会死循环。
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

}  // namespace weld