#pragma once

#include <QRect>

#include <limits>

#include "dr/core/ImageData.h"

namespace weld::dr {

class Densitometer {
public:
    struct Statistics {
        double mean = 0.0;
        double maximum = 0.0;
        double minimum = 0.0;
        double standardDeviation = 0.0;
        quint64 count = 0;
    };

    Densitometer() = default;

    enum class ReferenceSource {
        kNone,
        kImageMax,
        kPunched,
    };

    // 用当前影像的最大值当基准（Prompt §5.2 的降级策略）
    void calibrateFromImage(const ImageData& image);

    // 手动指定空曝基准灰度（用户用电子黑度计在空曝区打点得到）
    void setReferenceGray(double grayLevel);

    bool isCalibrated() const { return calibrated_; }
    double referenceGray() const { return referenceGray_; }
    ReferenceSource referenceSource() const { return referenceSource_; }

    // 读数是否只是相对量（基准来自影像最大值而非人工打点）
    bool isRelative() const { return referenceSource_ == ReferenceSource::kImageMax; }

    // 单点黑度
    double measure(quint16 raw) const;

    // 区域黑度统计（mean / max / min / stddev）
    Statistics measureRegion(const ImageData& image, const QRect& region) const;

    // 统计值的中文一行摘要（状态栏与「定量」区直接用）
    static QString describe(const Statistics& statistics);

    static constexpr double kInvalid = std::numeric_limits<double>::quiet_NaN();

private:
    double referenceGray_ = 0.0;
    bool calibrated_ = false;
    ReferenceSource referenceSource_ = ReferenceSource::kNone;
};

}