#pragma once

#include <QString>

namespace weld {

class UiSettings {
public:
    // 深色主题（默认 true —— 暗环境读片）
    static bool darkTheme();
    static void setDarkTheme(bool dark);

    // 未从 DICOM 读到间距时的默认像素间距，单位 mm/px（默认 0.2）
    static double defaultPixelSpacing();
    static void setDefaultPixelSpacing(double millimetersPerPixel);

    // 是否显示十字光标（默认 true）
    static bool crosshairVisible();
    static void setCrosshairVisible(bool visible);

    // 是否在画布边缘显示 mm 刻度尺（默认 false）
    static bool rulerSync();
    static void setRulerSync(bool enabled);

    // 滚轮缩放步长：每一格滚轮变化的百分比（默认 15 = 每格 ±15%）
    static int zoomStepPercent();
    static void setZoomStepPercent(int percent);

};

}