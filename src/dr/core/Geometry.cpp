#include "dr/core/Geometry.h"

#include <QtGlobal>

#include <cmath>

namespace weld::dr {
namespace Geometry {
namespace {

constexpr double kMaxTickPixels = 160.0;

constexpr double kPi = 3.14159265358979323846;

}

double lengthPx(const QPointF& from, const QPointF& to) {
    const double dx = to.x() - from.x();
    const double dy = to.y() - from.y();
    return std::sqrt(dx * dx + dy * dy);
}

double lengthMm(const QPointF& from, const QPointF& to, const PixelSpacing& spacing,
                bool* outValid) {
    if (outValid != nullptr) *outValid = false;
    if (!spacing.isPhysicalValid()) {
        return lengthPx(from, to);
    }

    const double sx = spacing.xMillimeters();
    const double sy = spacing.yMillimeters();
    const double dxMm = (to.x() - from.x()) * sx;
    const double dyMm = (to.y() - from.y()) * sy;
    if (outValid != nullptr) *outValid = true;
    return std::sqrt(dxMm * dxMm + dyMm * dyMm);
}

double areaMm2(const QSizeF& sizePx, const PixelSpacing& spacing, bool* outValid) {
    if (outValid != nullptr) *outValid = false;
    if (!spacing.isPhysicalValid()) return 0.0;
    const double sx = spacing.xMillimeters();
    const double sy = spacing.yMillimeters();
    if (outValid != nullptr) *outValid = true;
    return std::abs(sizePx.width() * sx) * std::abs(sizePx.height() * sy);
}

double circleAreaMm2(double radiusPx, const PixelSpacing& spacing, bool* outValid) {
    if (outValid != nullptr) *outValid = false;
    if (!spacing.isPhysicalValid() || radiusPx <= 0.0) return 0.0;
    if (outValid != nullptr) *outValid = true;
    return kPi * radiusPx * radiusPx * spacing.xMillimeters() * spacing.yMillimeters();
}

QRectF normalized(const QPointF& anchor, const QPointF& corner) {
    return QRectF(anchor, corner).normalized();
}

QPointF imageToView(const QPointF& imagePoint, double scale, const QPointF& offset) {
    return QPointF(imagePoint.x() * scale + offset.x(), imagePoint.y() * scale + offset.y());
}

QPointF viewToImage(const QPointF& viewPoint, double scale, const QPointF& offset) {
    if (scale <= 0.0) return {};
    return QPointF((viewPoint.x() - offset.x()) / scale,
                   (viewPoint.y() - offset.y()) / scale);
}

QPointF rotateQuarter(const QPointF& point, int quarters, int width, int height) {
    int turns = quarters % 4;
    if (turns < 0) turns += 4;

    QPointF result = point;
    int w = width;
    int h = height;
    for (int i = 0; i < turns; ++i) {
        result = QPointF(double(h) - result.y(), result.x());
        std::swap(w, h);
    }
    return result;
}

QPointF mirrorHorizontal(const QPointF& point, int width) {
    return QPointF(double(width) - point.x(), point.y());
}

QPointF mirrorVertical(const QPointF& point, int height) {
    return QPointF(point.x(), double(height) - point.y());
}

QSize rotatedSize(int width, int height, int quarters) {
    const int turns = ((quarters % 4) + 4) % 4;
    return (turns % 2 == 0) ? QSize(width, height) : QSize(height, width);
}

int normalizeQuarterTurns(int degrees) {
    int turns = (degrees / 90) % 4;
    if (turns < 0) turns += 4;
    return turns;
}

double rulerStepMm(double scale, const PixelSpacing& spacing, int minPixels) {
    if (scale <= 0.0 || !spacing.isPhysicalValid() || minPixels <= 0) return 1.0;

    const double mmPerViewPixel = spacing.xMillimeters() / scale;
    if (!(mmPerViewPixel > 0.0)) return 1.0;

    const double rawStep = mmPerViewPixel * double(minPixels);
    const double magnitude = std::pow(10.0, std::floor(std::log10(rawStep)));

    double step = magnitude;
    for (const double candidate : {1.0, 2.0, 5.0, 10.0}) {
        step = magnitude * candidate;
        if (step >= rawStep) break;
    }
    if (step / mmPerViewPixel > kMaxTickPixels && step > magnitude) {
        step = magnitude * 10.0;
    }
    return step;
}

double rulerTickOffsetMm(double mmValue, double scale, const PixelSpacing& spacing) {
    if (scale <= 0.0 || !spacing.isPhysicalValid()) return 0.0;
    return mmValue * scale / spacing.xMillimeters();
}

}
}