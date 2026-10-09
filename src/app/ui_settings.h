// 界面偏好的持久化（Prompt §3.4 设置页 / §八 M7）。
//
// 主题、默认像素间距、十字光标、标尺同步 —— 这四项此前**完全没有持久化**，
// 每次启动都回到出厂值。用户的感受是「我明明设过，怎么又变回去了」，
// 而这在界面上完全看不出原因。
//
// ⚠️ 每一项都给**出厂默认**，并且读取时做了范围校验。设置文件是可以被
//    手改的（也可能被旧版本写坏），读出 -5 的像素间距会让所有 mm 读数
//    变成负数 —— 宁可回落默认值。
#pragma once

#include <QString>

namespace weld {

/// 界面偏好读写（QSettings）。
class UiSettings {
public:
    /// 深色主题（默认 true —— 暗环境读片）。
    static bool darkTheme();
    static void setDarkTheme(bool dark);

    /// 未从 DICOM 读到间距时的默认像素间距，单位 mm/px（默认 0.2）。
    ///
    /// 默认 0.2 而不是 1.0：DR 平板的像素间距通常在 0.1~0.4 mm 之间，
    /// 1.0 会让 mm 读数差一个数量级，而「看起来像真的」比明显看错更危险。
    static double defaultPixelSpacing();
    static void setDefaultPixelSpacing(double millimetersPerPixel);

    /// 是否显示十字光标（默认 true）。
    static bool crosshairVisible();
    static void setCrosshairVisible(bool visible);

    /// 是否在画布边缘显示 mm 刻度尺（默认 false）。
    static bool rulerSync();
    static void setRulerSync(bool enabled);

    /// 出厂默认值，供「恢复默认」与测试使用。
    static double defaultPixelSpacingFallback();
};

}  // namespace weld