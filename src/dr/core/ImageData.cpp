#include "dr/core/ImageData.h"

#include <QtGlobal>

#include <cmath>

namespace weld::dr {

ImageData ImageData::create(int width, int height) {
    ImageData data;
    if (width <= 0 || height <= 0) return data;

    data.width_ = width;
    data.height_ = height;
    // QVector 的 size() 是 qsizetype；这里刻意不做宽度上限校验 ——
    // 4096×4096 就是 33.5M 元素（64MB），Qt 自己会抛 std::bad_alloc，
    // 由调用方（异步加载线程）转成给用户看的错误提示。
    data.pixels_.resize(qsizetype(width) * qsizetype(height));
    data.invalidateStatistics();
    return data;
}

ImageData ImageData::fromRaw(int width, int height, const quint16* pixels,
                             int stridePixels) {
    if (width <= 0 || height <= 0 || pixels == nullptr) return {};

    ImageData data = create(width, height);
    const int stride = stridePixels > 0 ? stridePixels : width;

    for (int y = 0; y < height; ++y) {
        const quint16* src = pixels + qsizetype(y) * qsizetype(stride);
        quint16* dst = data.pixels_.data() + qsizetype(y) * qsizetype(width);
        std::copy(src, src + width, dst);
    }
    data.invalidateStatistics();
    return data;
}

quint16 ImageData::valueAt(int x, int y) const {
    if (x < 0 || y < 0 || x >= width_ || y >= height_) return 0;
    return pixels_.at(qsizetype(y) * qsizetype(width_) + qsizetype(x));
}

void ImageData::setValueAt(int x, int y, quint16 value) {
    if (x < 0 || y < 0 || x >= width_ || y >= height_) return;
    pixels_[qsizetype(y) * qsizetype(width_) + qsizetype(x)] = value;
}

const quint16* ImageData::scanLine(int y) const {
    if (y < 0 || y >= height_ || pixels_.isEmpty()) return nullptr;
    return pixels_.constData() + qsizetype(y) * qsizetype(width_);
}

quint16* ImageData::mutableScanLine(int y) {
    if (y < 0 || y >= height_ || pixels_.isEmpty()) return nullptr;
    invalidateStatistics();
    return pixels_.data() + qsizetype(y) * qsizetype(width_);
}

const QVector<quint32>& ImageData::histogram() const {
    buildStatistics();
    return histogram_;
}

quint16 ImageData::minValue() const {
    buildStatistics();
    return minValue_;
}

quint16 ImageData::maxValue() const {
    buildStatistics();
    return maxValue_;
}

quint16 ImageData::percentile(double p) const {
    buildStatistics();
    if (histogram_.isEmpty()) return 0;

    // p 越界时钳到端点：调用方给 1.02 不该得到一个越界的下标。
    const double clamped = std::min(1.0, std::max(0.0, p));
    const qint64 total = qint64(width_) * qint64(height_);
    if (total <= 0) return 0;

    const qint64 target = static_cast<qint64>(clamped * double(total));

    qint64 accumulated = 0;
    for (int value = 0; value < histogram_.size(); ++value) {
        accumulated += histogram_.at(value);
        if (accumulated > target) return quint16(value);
    }
    return quint16(histogram_.size() - 1);
}

void ImageData::setSpacing(const PixelSpacing& spacing) {
    if (spacing_ == spacing) return;
    spacing_ = spacing;
    invalidateStatistics();
}

bool ImageData::qImageIsFullDepth(const QImage& image) {
    switch (image.format()) {
        case QImage::Format_Grayscale16:
        case QImage::Format_RGBX64:
        case QImage::Format_RGBA64:
        case QImage::Format_RGB16:
            return true;
        default:
            return false;
    }
}

ImageData ImageData::fromQImage(const QImage& image, bool* outLossy) {
    if (outLossy != nullptr) *outLossy = true;
    if (image.isNull()) return {};

    // ⚠️ 16bit 输入**不做转换**：直接搬字节。这样 qImageIsFullDepth() 为真时
    //    outLossy=false，调用方可以放心让黑度计参与定量。
    if (qImageIsFullDepth(image)) {
        const QImage gray16 =
            image.format() == QImage::Format_Grayscale16
                ? image
                : image.convertToFormat(QImage::Format_Grayscale16);
        if (outLossy != nullptr) *outLossy = false;

        ImageData out = create(gray16.width(), gray16.height());
        for (int y = 0; y < gray16.height(); ++y) {
            const quint16* src =
                reinterpret_cast<const quint16*>(gray16.constScanLine(y));
            quint16* dst = out.mutableScanLine(y);
            if (src == nullptr || dst == nullptr) continue;
            for (int x = 0; x < gray16.width(); ++x) dst[x] = src[x];
        }
        return out;
    }

    // 8bit → 16bit。灰度化后 × 257。
    //
    // ⚠️ 系数是 **257** 而不是 256：256 会把 255 抬到 65280，域不满 0.4%。
    //    黑度换算的分母直接受影响，257 让 255 精确落到 65535。
    const QImage gray =
        image.format() == QImage::Format_Grayscale8
            ? image
            : image.convertToFormat(QImage::Format_Grayscale8);

    ImageData out = create(gray.width(), gray.height());
    for (int y = 0; y < gray.height(); ++y) {
        const uchar* src = gray.constScanLine(y);
        quint16* dst = out.mutableScanLine(y);
        if (src == nullptr || dst == nullptr) continue;
        for (int x = 0; x < gray.width(); ++x) dst[x] = quint16(src[x]) * 257u;
    }
    return out;
}

void ImageData::clear() {
    width_ = 0;
    height_ = 0;
    pixels_.clear();
    pixels_.shrink_to_fit();
    invalidateStatistics();
}

void ImageData::buildStatistics() const {
    if (statisticsReady_) return;

    // 影像被 setValueAt 改过：缓存失效，重建。
    histogram_.clear();
    histogram_.resize(65536);
    histogram_.fill(0);
    if (pixels_.isEmpty()) {
        minValue_ = 0;
        maxValue_ = 0;
        statisticsReady_ = true;
        return;
    }

    quint32 low = 0xFFFF;
    quint32 high = 0;
    // 一次遍历同时出直方图与 min/max —— 32MB 影像扫两遍要 30ms 起，
    // 拖动 W/L 时是能感觉到的抖动。
    for (const quint16 value : pixels_) {
        histogram_[value] += 1;
        if (value < low) low = value;
        if (value > high) high = value;
    }
    minValue_ = quint16(low);
    maxValue_ = quint16(high);
    statisticsReady_ = true;
}

}  // namespace weld::dr