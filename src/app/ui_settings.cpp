#include "app/ui_settings.h"

#include <QSettings>

namespace weld {
namespace {

constexpr const char* kDarkTheme = "ui/darkTheme";
constexpr const char* kDefaultSpacing = "ui/defaultPixelSpacing";
constexpr const char* kCrosshair = "ui/crosshairVisible";
constexpr const char* kRulerSync = "ui/rulerSync";
constexpr const char* kZoomStep = "ui/zoomStepPercent";

constexpr int kMinZoomStepPercent = 5;
constexpr int kMaxZoomStepPercent = 100;
constexpr int kZoomStepFallback = 15;

constexpr double kMinSpacing = 0.001;
constexpr double kMaxSpacing = 10.0;

constexpr double kSpacingFallback = 0.2;

}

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
    if (!ok || !(value >= kMinSpacing) || !(value <= kMaxSpacing)) {
        return kSpacingFallback;
    }
    return value;
}

void UiSettings::setDefaultPixelSpacing(double millimetersPerPixel) {
    if (!(millimetersPerPixel >= kMinSpacing) || !(millimetersPerPixel <= kMaxSpacing)) {
        return;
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

}