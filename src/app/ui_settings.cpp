#include "app/ui_settings.h"

#include <QSettings>

namespace weld {
namespace {

constexpr const char* kDarkTheme = "ui/darkTheme";
constexpr const char* kDefaultSpacing = "ui/defaultPixelSpacing";
constexpr const char* kCrosshair = "ui/crosshairVisible";
constexpr const char* kRulerSync = "ui/rulerSync";
constexpr const char* kZoomStep = "ui/zoomStepPercent";

/// 滚轮缩放步长（%）的合理区间。
///
/// 太小（1%）用户会觉得「滚了没反应」，正是这一项要修的老毛病；太大
/// （>100%）一格就冲到缩放上下限。默认 15%。
constexpr int kMinZoomStepPercent = 5;
constexpr int kMaxZoomStepPercent = 100;
constexpr int kZoomStepFallback = 15;

/// 像素间距的合理区间（mm/px）。
///
/// 与 ReviewPage 标定时的上下限同源：DR 平板常见 0.05~1.5，放宽到
/// 0.001~10 是为了容纳工业 CT 与显微成像这类极端场景，同时挡住
/// 明显写错的值（0、负数、1000）。
constexpr double kMinSpacing = 0.001;
constexpr double kMaxSpacing = 10.0;

constexpr double kSpacingFallback = 0.2;

}  // namespace

bool UiSettings::darkTheme() {
    QSettings settings;
    return settings.value(QString::fromLatin1(kDarkTheme), true).toBool();
}

void UiSettings::setDarkTheme(bool dark) {
    QSettings settings;
    settings.setValue(QString::fromLatin1(kDarkTheme), dark);
}

double UiSettings::defaultPixelSpacing() {
    QSettings settings;
    bool ok = false;
    const double value =
        settings.value(QString::fromLatin1(kDefaultSpacing), kSpacingFallback).toDouble(&ok);
    // ⚠️ 设置文件可以被手改，也可能被旧版本写坏。读出 0 / 负数 / 天文数字
    //    时回落默认值 —— 负间距会让所有 mm 读数静默算错，而界面上
    //    完全看不出来。
    if (!ok || !(value >= kMinSpacing) || !(value <= kMaxSpacing)) {
        return kSpacingFallback;
    }
    return value;
}

void UiSettings::setDefaultPixelSpacing(double millimetersPerPixel) {
    if (!(millimetersPerPixel >= kMinSpacing) || !(millimetersPerPixel <= kMaxSpacing)) {
        return;  ///< 非法值直接不写，保留上一次的有效设置
    }
    QSettings settings;
    settings.setValue(QString::fromLatin1(kDefaultSpacing), millimetersPerPixel);
}

bool UiSettings::crosshairVisible() {
    QSettings settings;
    return settings.value(QString::fromLatin1(kCrosshair), true).toBool();
}

void UiSettings::setCrosshairVisible(bool visible) {
    QSettings settings;
    settings.setValue(QString::fromLatin1(kCrosshair), visible);
}

bool UiSettings::rulerSync() {
    QSettings settings;
    return settings.value(QString::fromLatin1(kRulerSync), false).toBool();
}

void UiSettings::setRulerSync(bool enabled) {
    QSettings settings;
    settings.setValue(QString::fromLatin1(kRulerSync), enabled);
}

int UiSettings::zoomStepPercent() {
    QSettings settings;
    bool ok = false;
    const int value =
        settings.value(QString::fromLatin1(kZoomStep), kZoomStepFallback).toInt(&ok);
    if (!ok || value < kMinZoomStepPercent || value > kMaxZoomStepPercent) {
        return kZoomStepFallback;
    }
    return value;
}

void UiSettings::setZoomStepPercent(int percent) {
    if (percent < kMinZoomStepPercent || percent > kMaxZoomStepPercent) return;
    QSettings settings;
    settings.setValue(QString::fromLatin1(kZoomStep), percent);
}

}  // namespace weld