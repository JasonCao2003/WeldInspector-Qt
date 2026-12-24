#pragma once

#include <QImage>
#include <QMetaType>
#include <QRect>
#include <QString>
#include <QVariantMap>
#include <QVector>

#include "dr/core/PixelSpacing.h"

namespace weld::dr {

class ImageData {
public:
    ImageData() = default;

    // 分配 width×height 的全 0 缓冲
    static ImageData create(int width, int height);

    // 由调用方的像素缓冲构造（深拷贝，不共享内存）
    static ImageData fromRaw(int width, int height, const quint16* pixels,
                             int stridePixels = 0);

    bool isNull() const { return pixels_.isEmpty() || width_ <= 0 || height_ <= 0; }

    int width() const { return width_; }
    int height() const { return height_; }

    // 影像矩形（0,0,width,height）
    QRect rect() const {
        if (isNull()) return {};
        return QRect(0, 0, width_, height_);
    }

    // 本类恒为 16bit —— DICONDE 的胶片灰度值域就是 0~65535
    int bitDepth() const { return 16; }

    qint64 pixelCount() const { return qint64(width_) * qint64(height_); }

    // 读单个像素（越界返回 0，不抛异常 —— 评片时越界通常来自越界的橡皮筋框）
    quint16 valueAt(int x, int y) const;

    // 写单个像素（越界直接忽略）
    void setValueAt(int x, int y, quint16 value);

    // 第 y 行的只读指针；越界返回 nullptr
    const quint16* scanLine(int y) const;

    // 第 y 行的可写指针；越界返回 nullptr
    quint16* mutableScanLine(int y);

    // 整块像素的只读指针
    const quint16* constPixels() const { return pixels_.constData(); }

    // 直方图（65536 桶），首次调用时构建并缓存
    const QVector<quint32>& histogram() const;

    // 像素最小/最大值（内部触发直方图构建）
    quint16 minValue() const;
    quint16 maxValue() const;

    // 直方图分位数
    quint16 percentile(double p) const;

    PixelSpacing& spacing() { return spacing_; }
    const PixelSpacing& spacing() const { return spacing_; }

    // 换间距会作废直方图缓存（默认 W/L 是从直方图推的）
    void setSpacing(const PixelSpacing& spacing);

    // 原始文件路径
    QString sourcePath() const { return sourcePath_; }
    void setSourcePath(const QString& path) { sourcePath_ = path; }

    // 附加元数据（DICOM Tag 扁平表等）
    QVariantMap& meta() { return meta_; }
    const QVariantMap& meta() const { return meta_; }
    void setMeta(QVariantMap meta) { meta_ = std::move(meta); }

    // 由 8bit QImage 抬升为 16bit（灰度取 R 通道，值 × 257）
    static ImageData fromQImage(const QImage& image, bool* outLossy = nullptr);

    // 输入位深是否已达 16bit（即抬升不损失精度）
    static bool qImageIsFullDepth(const QImage& image);

    // 释放像素缓冲并回到「空影像」状态（保留 spacing 与 meta）
    void clear();

private:
    // 惰性构建直方图与 min/max
    void buildStatistics() const;
    // 作废直方图缓存（换间距 / 从 QImage 灌入新像素之后调用）
    void invalidateStatistics() { statisticsReady_ = false; }

    int width_ = 0;
    int height_ = 0;
    QVector<quint16> pixels_;

    mutable QVector<quint32> histogram_;
    mutable bool statisticsReady_ = false;
    mutable quint16 minValue_ = 0;
    mutable quint16 maxValue_ = 0;

    PixelSpacing spacing_;
    QString sourcePath_;
    QVariantMap meta_;
};

}

Q_DECLARE_METATYPE(weld::dr::ImageData)