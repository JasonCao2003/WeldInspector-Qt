#pragma once

#include <QList>
#include <QObject>
#include <QPixmap>

#include "dr/core/ImageData.h"
#include "dr/core/PixelSpacing.h"
#include "dr/io/RawDecoder.h"

#include <atomic>

template <typename T>
class QFutureWatcher;

namespace weld {

using RawFutureWatcher = QFutureWatcher<dr::io::RawImage>;

class ReviewImageLoader : public QObject {
    Q_OBJECT

public:
    explicit ReviewImageLoader(QObject* parent = nullptr);
    ~ReviewImageLoader() override;

    // 请求加载一张影像
    void load(qint64 imageId, const QString& originalPath, const QString& previewPath);

    // 取消当前请求（切页时调）
    void cancel();

    // 销毁时必须等正在跑的解码结束 —— 否则回调会打到已析构的对象上
    void waitForFinished();

    bool isBusy() const { return busy_.load(); }

signals:
    // 占位图已就绪（可以立刻显示）
    void placeholderReady(qint64 imageId, const QPixmap& pixmap);

    // 16bit 原值解码完成
    void rawReady(qint64 imageId, const dr::ImageData& image,
                  const dr::PixelSpacing& spacing, const QVariantMap& tags,
                  int windowWidth, int windowLevel, const QString& failed);

    // 原图彻底不可用（连预览都读不出来）
    void loadFailed(qint64 imageId, const QString& reason);

private:
    std::atomic<qint64> activeToken_{0};
    std::atomic<qint64> nextToken_{0};
    std::atomic<bool> busy_{false};

    QList<RawFutureWatcher*> pendingWatchers_;

    // 占位图解码线程（很轻，直接同步做即可）
    QPixmap loadPlaceholder(const QString& path) const;
};

}