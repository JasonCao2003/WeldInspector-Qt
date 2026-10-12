// 复核页的影像加载器：**预览占位 → 16bit 原值替换**。
//
// 为什么要两段式：
//   1. 预览 JPEG 已在库里且很小，几十毫秒就能显示 —— 首屏不等解码。
//   2. 但预览是 8bit **有损** JPEG（Repository::storePreview 压到 2MB），
//      窗宽窗位 / 吸管 / 电子黑度计在它上面全都不成立。所以后台解原图，
//      解完把底图换成真 16bit。
//
// ⚠️ **不能反过来**（先解原图再显示）：4096² DICOM 解码 300~800ms，
//    复核员连续切图时会明显感觉到卡。每张图都等解码，一天几百张就废了。
//
// ⚠️ **并发只允许一张**。切图时新请求会让旧请求的结果作废（token 比对），
//    但**不取消**正在跑的解码 —— GDCM 的 ImageReader 不可中断，
//    半路杀掉只会留下一个泄漏的 Image 对象。作废足够：旧结果丢弃即可。
#pragma once

#include <QList>
#include <QObject>
#include <QPixmap>

#include "dr/core/ImageData.h"
#include "dr/core/PixelSpacing.h"
#include "dr/io/RawDecoder.h"

#include <atomic>

// QFutureWatcher 是模板类，头文件里只用到指针 —— 前置声明即可，
// 不必把 <QFutureWatcher> 拖进每个包含本头文件的翻译单元。
template <typename T>
class QFutureWatcher;

namespace weld {

/// 后台解码用的 future 类型（见 dr/io/RawDecoder.h）。
using RawFutureWatcher = QFutureWatcher<dr::io::RawImage>;

class ReviewImageLoader : public QObject {
    Q_OBJECT

public:
    explicit ReviewImageLoader(QObject* parent = nullptr);
    ~ReviewImageLoader() override;

    /// 请求加载一张影像。
    ///
    /// @param imageId   DB 主键。
    /// @param originalPath 原图绝对路径（raw 16bit 来源）。
    /// @param previewPath 预览图绝对路径（占位来源）。为空则不解码原图，
    ///        直接用原图的 QImage 兜底。
    void load(qint64 imageId, const QString& originalPath, const QString& previewPath);

    /// 取消当前请求（切页时调）。已在跑的解码会跑完但结果被丢弃。
    void cancel();

    /// 销毁时必须等正在跑的解码结束 —— 否则回调会打到已析构的对象上。
    ///
    /// 这是**阻塞**的。解码最坏 800ms，析构时卡一下可以接受；
    /// 不断的话是必崩。
    void waitForFinished();

    bool isBusy() const { return busy_.load(); }

signals:
    /// 占位图已就绪（可以立刻显示）。
    void placeholderReady(qint64 imageId, const QPixmap& pixmap);

    /// 16bit 原值解码完成。failed 非空表示失败（原因）。
    ///
    /// @param windowWidth/windowLevel DICOM 自带窗宽窗位（0 = 文件没带）。
    void rawReady(qint64 imageId, const dr::ImageData& image,
                  const dr::PixelSpacing& spacing, const QVariantMap& tags,
                  int windowWidth, int windowLevel, const QString& failed);

    /// 原图彻底不可用（连预览都读不出来）。
    void loadFailed(qint64 imageId, const QString& reason);

private:
    /// 正在跑的那个解码请求的 token。
    std::atomic<qint64> activeToken_{0};
    /// 自增 token。新请求 token 更大，老请求的结果据此作废。
    std::atomic<qint64> nextToken_{0};
    std::atomic<bool> busy_{false};

    /// 在途的解码 watcher。**非拥有指针** —— 它们的父对象是本对象，
    /// 由 Qt 回收；这里只用来在析构时逐个断开 + 等待。
    ///
    /// ⚠️ 不能用 findChildren<QFutureWatcher<RawImage>*>()：那个模板
    ///    要求类型参数带 Q_OBJECT，RawImage 只是个结构体，会编译失败。
    QList<RawFutureWatcher*> pendingWatchers_;

    /// 占位图解码线程（很轻，直接同步做即可）。
    QPixmap loadPlaceholder(const QString& path) const;
};

}  // namespace weld