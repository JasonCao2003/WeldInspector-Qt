#pragma once

#include <QString>

#include "core/imaging_defaults.h"

namespace weld::dr {

class PixelSpacing {
public:
    enum class Source {
        kDefault = 0,
        kFallback = 1,
        kManual = 2,
        kDicomTag = 3,
        kProjectFile = 4
    };

    static constexpr double kDefaultMillimeters = 1.0;

    static constexpr double kFallbackMillimeters = weld::kDefaultPixelSpacingMm;

    // 默认构造：1.0 mm/px 且未标定（kDefault）—— 物理换算会拒绝它
    PixelSpacing() = default;

    // 显式给定 x/y 间距
    PixelSpacing(double x, double y, const QString& unit = QStringLiteral("mm"),
                 Source source = Source::kManual);

    // 归一化到 mm/px 的 X/Y 间距（cm 会在这里折算）
    double xMillimeters() const { return toMillimeters(x_); }
    double yMillimeters() const { return toMillimeters(y_); }

    // 原始记录值（未经单位折算），供「重新编辑」用
    double rawX() const { return x_; }
    double rawY() const { return y_; }

    // "mm" 或 "cm"
    QString unit() const { return unit_; }

    // 是否经过标定（kDefault 视为未标定）
    bool isCalibrated() const { return source_ != Source::kDefault; }

    Source source() const { return source_; }

    // 数值是否合理：正有限数，且单位受支持
    bool isValid() const;

    // 是否可用于物理换算：数值合理 且 已被标定
    bool isPhysicalValid() const { return isValid() && isCalibrated(); }

    // 人工设定间距（走 kManual 来源）
    void setManual(double x, double y, const QString& unit = QStringLiteral("mm"));

    // 直接指定来源（读 DICOM Tag / 读项目文件时用）
    void set(double x, double y, const QString& unit, Source source);

    // 解析 DICOM 的 PixelSpacing 字符串："0.2\\0.2"
    static PixelSpacing fromDicomString(const QString& text);

    // 设备缺省间距（0.0313 mm/px，来源 kFallback）
    static PixelSpacing fallbackDefault();

    // 序列化为 DICOM 风格："0.200\\0.200"
    QString toDicomString(int decimals = 3) const;

    // "0.200 mm/px × 0.200 mm/px"
    QString toDisplayString(int decimals = 3) const;

    bool operator==(const PixelSpacing& other) const;
    bool operator!=(const PixelSpacing& other) const { return !(*this == other); }

private:
    // 按 unit_ 把原始值折算成 mm/px
    double toMillimeters(double value) const;

    double x_ = kDefaultMillimeters;
    double y_ = kDefaultMillimeters;
    QString unit_ = QStringLiteral("mm");
    Source source_ = Source::kDefault;
};

// 来源枚举的中文名，给 UI 的 Tooltip 用
QString pixelSpacingSourceName(PixelSpacing::Source source);

}