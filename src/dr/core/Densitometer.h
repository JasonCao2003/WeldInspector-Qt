// 电子黑度计。
//
//     D = log10(I0 / I)
//
// I0 = 空曝基准灰度，I = 待测点的灰度（两者同在 16bit 域）。
// **未经标定前这个数没有物理意义** —— 所以未标定时不给结果，只给警告。
//
// ⚠️ 本文件属 core 层：**不得 include <QtWidgets>**。
#pragma once

#include <QRect>

#include <limits>

#include "dr/core/ImageData.h"

namespace weld::dr {

/// 电子黑度测量。
class Densitometer {
public:
    /// 区域测量统计。全部字段都是**黑度值**（不是灰度）。
    struct Statistics {
        double mean = 0.0;    ///< 平均黑度
        double maximum = 0.0;  ///< 最大黑度（对应最亮处）
        double minimum = 0.0;  ///< 最小黑度（对应最暗处）
        double standardDeviation = 0.0;
        quint64 count = 0;     ///< 参与统计的像素数
    };

    Densitometer() = default;

    /// 基准来源。黑度是相对量 —— D = log10(I0/I) 里的 I0 是什么，
    /// 直接决定这个数字能不能拿去和别的片子比。
    enum class ReferenceSource {
        kNone,      ///< 尚未取得基准，任何读数都无效
        kImageMax,  ///< 降级：拿本图最大值当空曝（Prompt §5.2）
        kPunched,   ///< 人工在空曝区打点取得（可跨图比对）
    };

    /// 用当前影像的最大值当基准（Prompt §5.2 的降级策略）。
    ///
    /// 来源标为 `kImageMax` —— **能测出数**，但 UI 必须提示「相对值」：
    /// 基准是这张图自己最亮处，不是曝光片上的空曝区，跨图没有可比性。
    void calibrateFromImage(const ImageData& image);

    /// 手动指定空曝基准灰度（用户用电子黑度计在空曝区打点得到）。
    void setReferenceGray(double grayLevel);

    bool isCalibrated() const { return calibrated_; }
    double referenceGray() const { return referenceGray_; }
    ReferenceSource referenceSource() const { return referenceSource_; }

    /// 读数是否只是**相对量**（基准来自影像最大值而非人工打点）。
    ///
    /// UI 用它决定要不要在读数旁边挂「相对值」标签。把相对量当真值写进
    /// 评片单，是黑度这个功能最典型的误用。
    bool isRelative() const { return referenceSource_ == ReferenceSource::kImageMax; }

    /// 单点黑度。
    ///
    /// @param raw 待测点的 16bit 灰度。
    /// @return 黑度值；未标定或基准/读数非法时返回 `kInvalid`（NaN）。
    double measure(quint16 raw) const;

    /// 区域黑度统计（mean / max / min / stddev）。
    ///
    /// 区域会被裁到影像范围内；裁完为空时返回 count == 0 的全零统计。
    Statistics measureRegion(const ImageData& image, const QRect& region) const;

    /// 统计值的中文一行摘要（状态栏与「定量」区直接用）。
    static QString describe(const Statistics& statistics);

    /// 未标定 / 输入非法时的返回值。
    ///
    /// 刻意用 NaN 而不是 0.0：黑度 0 是**合法结果**（读数恰好等于基准），
    /// 用 0 当哨兵会把「测到了」和「没测到」混成同一个数。调用方一律用
    /// `std::isnan(...)` 判无效。
    static constexpr double kInvalid = std::numeric_limits<double>::quiet_NaN();

private:
    double referenceGray_ = 0.0;
    bool calibrated_ = false;
    ReferenceSource referenceSource_ = ReferenceSource::kNone;
};

}  // namespace weld::dr