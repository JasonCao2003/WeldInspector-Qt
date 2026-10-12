// 像素间距（mm/pixel）。
//
// 评片软件的「物理量 ↔ 像素量」换算基础。X/Y 各允许一个值 —— 平板
// 探测器与 CR 板的采样间距通常相等，但**不能假设**：某些采集链会做
// 非等比缩放，非等比时长度换算必须分别乘 sx/sy（见 Geometry）。
//
// 取值优先级（Prompt §5.3）：项目文件 > DICONDE Tag > 手动校正 > 设备缺省 0.0313 > 未标定 1.0。
// 优先级体现为 Source 枚举，UI 用来提示「当前这个间距是怎么来的」。
//
// ⚠️ 本文件属 core 层：**不得 include <QtWidgets>**，也不得触碰 DCMTK/GDCM。
#pragma once

#include <QString>

#include "core/imaging_defaults.h"

namespace weld::dr {

/// 像素间距。单位默认 mm，可换 cm（换算只影响显示，存储时统一折算回 mm）。
class PixelSpacing {
public:
    /// 间距的来源。数值越大优先级越高，`kDefault` 最低。
    enum class Source {
        kDefault = 0,    ///< 用出厂默认值 1.0 mm/px（**未标定**，物理换算拒绝）
        kFallback = 1,   ///< 影像不带间距数据时的设备缺省值 0.0313 mm/px
        kManual = 2,     ///< 用户在「像素间距校正」里拉线量出来的
        kDicomTag = 3,   ///< 从 (0028,0030) / (0018,1164) 读到
        kProjectFile = 4 ///< 从评定 JSON 的 pixelSpacing 段读到
    };

    static constexpr double kDefaultMillimeters = 1.0;

    /// 无间距数据时的设备缺省值（mm/px）。
    ///
    /// ⚠️ 这是**假定值、不是量出来的**：本机射线源（见 Dicom源信息）的
    ///    (0028,0030) 恒为 0.0313\0.0313。既没有 DICOM 间距、也没有人工
    ///    标定的图（JPG/PNG/TIFF…）按它换算，好过让刻度尺退化成 px。
    ///    来源标成 kFallback，UI 用 pixelSpacingSourceName() 明示是缺省值。
    ///    常量定义在 core/imaging_defaults.h（weldcore 也要用同一个值）。
    static constexpr double kFallbackMillimeters = weld::kDefaultPixelSpacingMm;

    /// 默认构造：1.0 mm/px 且**未标定**（kDefault）—— 物理换算会拒绝它。
    PixelSpacing() = default;

    /// 显式给定 x/y 间距。
    ///
    /// @param source 默认 kManual，因为**调用方明确给了数值**，这就是一次
    ///        标定。若默认成 kDefault，那么 `PixelSpacing(0.2, 0.2)` 明明
    ///        传了真实间距却仍被判为「未标定」，Geometry 一律拒绝换算 ——
    ///        这正是最早那版测试的失败原因。
    PixelSpacing(double x, double y, const QString& unit = QStringLiteral("mm"),
                 Source source = Source::kManual);

    /// 归一化到 **mm/px** 的 X/Y 间距（cm 会在这里折算）。
    double xMillimeters() const { return toMillimeters(x_); }
    double yMillimeters() const { return toMillimeters(y_); }

    /// 原始记录值（未经单位折算），供「重新编辑」用。
    double rawX() const { return x_; }
    double rawY() const { return y_; }

    /// "mm" 或 "cm"。
    QString unit() const { return unit_; }

    /// 是否经过标定（kDefault 视为未标定）。
    bool isCalibrated() const { return source_ != Source::kDefault; }

    Source source() const { return source_; }

    /// 数值是否合理：正有限数，且单位受支持。
    ///
    /// ⚠️ **这不代表间距可信。** 默认构造出来的 `PixelSpacing()` 数值上
    ///    完全合理（1.0 mm/px），但它是**没标定过的占位值**。拿它算 mm
    ///    会给出一个看起来专业、实际错误的数（0.2 mm/px 的胶片按 1.0 算，
    ///    长度会大 5 倍）。所以物理换算必须用 isPhysicalValid()。
    bool isValid() const;

    /// 是否可用于物理换算：数值合理 **且** 已被标定。
    ///
    /// 这是 Geometry 的统一入口判据 —— 长度/面积/标尺全部只认它。
    bool isPhysicalValid() const { return isValid() && isCalibrated(); }

    /// 人工设定间距（走 kManual 来源）。
    void setManual(double x, double y, const QString& unit = QStringLiteral("mm"));

    /// 直接指定来源（读 DICOM Tag / 读项目文件时用）。
    void set(double x, double y, const QString& unit, Source source);

    /// 解析 DICOM 的 PixelSpacing 字符串："0.2\\0.2"。
    ///
    /// 只取第一个值作为等方间距（X=Y）；DICOM 的两个值分别是行/列间距，
    /// 多数采集链两者相同，差异项由「像素间距校正」覆盖。
    /// @return 解析失败返回 kDefault 来源的空对象。
    static PixelSpacing fromDicomString(const QString& text);

    /// 设备缺省间距（0.0313 mm/px，来源 kFallback）。
    /// 影像既无 DICOM 间距、又无人工标定时用它兜底，让刻度尺仍能换算 mm。
    static PixelSpacing fallbackDefault();

    /// 序列化为 DICOM 风格："0.200\\0.200"。
    QString toDicomString(int decimals = 3) const;

    /// "0.200 mm/px × 0.200 mm/px"
    QString toDisplayString(int decimals = 3) const;

    bool operator==(const PixelSpacing& other) const;
    bool operator!=(const PixelSpacing& other) const { return !(*this == other); }

private:
    /// 按 unit_ 把原始值折算成 mm/px。非静态 —— 它要读 unit_。
    double toMillimeters(double value) const;

    double x_ = kDefaultMillimeters;
    double y_ = kDefaultMillimeters;
    QString unit_ = QStringLiteral("mm");
    Source source_ = Source::kDefault;
};

/// 来源枚举的中文名，给 UI 的 Tooltip 用。
QString pixelSpacingSourceName(PixelSpacing::Source source);

}  // namespace weld::dr