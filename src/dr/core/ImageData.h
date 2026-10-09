// 16bit 灰度影像容器。
//
// 评片用的原始像素**不做任何预处理**：WindowLevelLut 只负责「映射到 8bit
// 显示」，正片/负片、窗宽窗位旋转镜像都不得写回这里。这是 M3 里「拖 W/L
// 时禁止重新解码 DICOM、必须 ≥60fps」的前提。
//
// 与既有 core/decode 的关系：decode 走「读文件 → 8bit RGB → 送推理」，
// 那是**推理路径**；本类是**评片路径**，保留 16bit 原值以便吸管 / 黑度计
// 读到真实灰度。二者互不覆盖。
//
// ⚠️ 本文件属 core 层：**不得 include <QtWidgets>**，也不得触碰 DCMTK/GDCM。
#pragma once

#include <QImage>
#include <QMetaType>
#include <QRect>
#include <QString>
#include <QVariantMap>
#include <QVector>

#include "dr/core/PixelSpacing.h"

namespace weld::dr {

/// 一张 16bit 灰度影像 + 其物理与 DICOM 元数据。
///
/// 内存布局固定为 **行连续**（stride = width × 2 字节），这样 LUT 映射可以
/// 走一条紧凑循环、QImage 构造也不用逐行拼接。
class ImageData {
public:
    ImageData() = default;

    /// 分配 width×height 的全 0 缓冲。
    static ImageData create(int width, int height);

    /// 由调用方的像素缓冲构造（**深拷贝**，不共享内存）。
    /// @param stridePixels 每行像素数；<=0 时按 width 处理。
    static ImageData fromRaw(int width, int height, const quint16* pixels,
                             int stridePixels = 0);

    bool isNull() const { return pixels_.isEmpty() || width_ <= 0 || height_ <= 0; }

    int width() const { return width_; }
    int height() const { return height_; }

    /// 影像矩形（0,0,width,height）。空影像返回空 QRect。
    QRect rect() const {
        if (isNull()) return {};
        return QRect(0, 0, width_, height_);
    }

    /// 本类恒为 16bit —— DICONDE 的胶片灰度值域就是 0~65535。
    int bitDepth() const { return 16; }

    qint64 pixelCount() const { return qint64(width_) * qint64(height_); }

    /// 读单个像素（越界返回 0，不抛异常 —— 评片时越界通常来自越界的橡皮筋框）。
    quint16 valueAt(int x, int y) const;

    /// 写单个像素（越界直接忽略）。
    void setValueAt(int x, int y, quint16 value);

    /// 第 y 行的只读指针；越界返回 nullptr。
    const quint16* scanLine(int y) const;

    /// 第 y 行的可写指针；越界返回 nullptr。
    ///
    /// ⚠️ 写入会让直方图缓存失效。需要批量填像素（如 ImageData::fromQImage）
    ///    时用它 —— 逐格调 setValueAt 会在每个元素上重建 65536 桶的直方图。
    quint16* mutableScanLine(int y);

    /// 整块像素的只读指针。用于 LUT 映射这类「整图顺序扫」的场合。
    const quint16* constPixels() const { return pixels_.constData(); }

    /// 直方图（65536 桶），首次调用时构建并缓存。
    const QVector<quint32>& histogram() const;

    /// 像素最小/最大值（内部触发直方图构建）。
    quint16 minValue() const;
    quint16 maxValue() const;

    /// 直方图分位数。
    /// @param p 落在 [0.0, 1.0]。0.02 表示 2% 分位。
    /// @return 该分位对应的灰度值；影像为空返回 0。
    quint16 percentile(double p) const;

    PixelSpacing& spacing() { return spacing_; }
    const PixelSpacing& spacing() const { return spacing_; }

    /// 换间距会作废直方图缓存（默认 W/L 是从直方图推的）。
    void setSpacing(const PixelSpacing& spacing);

    /// 原始文件路径。仅作展示与「另存为」的默认名。
    QString sourcePath() const { return sourcePath_; }
    void setSourcePath(const QString& path) { sourcePath_ = path; }

    /// 附加元数据（DICOM Tag 扁平表等）。不参与几何/显示。
    QVariantMap& meta() { return meta_; }
    const QVariantMap& meta() const { return meta_; }
    void setMeta(QVariantMap meta) { meta_ = std::move(meta); }

    /// 由 8bit QImage 抬升为 16bit（灰度取 R 通道，值 × 257）。
    ///
    /// ⚠️ **这是有损的**：输入只有 256 级，抬到 65535 之后 16bit 域里
    ///    有 257 个空档。窗宽窗位仍能工作，但电子黑度计没有物理意义 ——
    ///    调用方**必须**通过 outLossy 把这件事告诉用户，不能让它静默生效。
    ///
    /// @param outLossy 可选；置为 true 表示输入位深 < 16。
    static ImageData fromQImage(const QImage& image, bool* outLossy = nullptr);

    /// 输入位深是否已达 16bit（即抬升不损失精度）。
    static bool qImageIsFullDepth(const QImage& image);

    /// 释放像素缓冲并回到「空影像」状态（保留 spacing 与 meta）。
    void clear();

private:
    /// 惰性构建直方图与 min/max。已构建则直接返回。
    void buildStatistics() const;
    /// 作废直方图缓存（换间距 / 从 QImage 灌入新像素之后调用）。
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

}  // namespace weld::dr

Q_DECLARE_METATYPE(weld::dr::ImageData)