#include "dr/core/Geometry.h"

#include <QtGlobal>

#include <cmath>

namespace weld::dr {
namespace Geometry {
namespace {

/// 刻度选择的目标区间（视图像素）。
constexpr double kMaxTickPixels = 160.0;

/// 圆周率。不用 <cmath> 的 M_PI：MSVC 默认不定义它（除非先定义
/// _USE_MATH_DEFINES），自备常量跨平台更省心。
constexpr double kPi = 3.14159265358979323846;

}  // namespace

double lengthPx(const QPointF& from, const QPointF& to) {
    const double dx = to.x() - from.x();
    const double dy = to.y() - from.y();
    return std::sqrt(dx * dx + dy * dy);
}

double lengthMm(const QPointF& from, const QPointF& to, const PixelSpacing& spacing,
                bool* outValid) {
    if (outValid != nullptr) *outValid = false;
    if (!spacing.isPhysicalValid()) {
        // 没标定时给 px 而不是 0 —— 「拿不到 mm」和「距离是 0」是两回事，
        // UI 才能显示 "123 px（间距未标定）" 而不是 "0 mm"。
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
    // 非等比间距下圆会变成椭圆，物理面积用几何平均半径：
    // r² * sx * sy —— 这正是 π*(r·sx)*(r·sy)。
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
    // 归一到 [0, 4)：传 -1（顺时针 90°）与传 3 等价。
    int turns = quarters % 4;
    if (turns < 0) turns += 4;

    QPointF result = point;
    // 每逆时针转一次，宽高也跟着交换一次。循环里逐次更新 w/h，
    // 这样 270°（turns=3）走完三轮自然得到正确的坐标系。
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

    // 1 视图像素对应多少 mm。
    const double mmPerViewPixel = spacing.xMillimeters() / scale;
    if (!(mmPerViewPixel > 0.0)) return 1.0;

    // 最小刻度对应的 mm 值。
    const double rawStep = mmPerViewPixel * double(minPixels);
    const double magnitude = std::pow(10.0, std::floor(std::log10(rawStep)));

    // 1 / 2 / 5 阶梯。取第一个不小于 rawStep 的候选。
    double step = magnitude;
    for (const double candidate : {1.0, 2.0, 5.0, 10.0}) {
        step = magnitude * candidate;
        if (step >= rawStep) break;
    }
    // 上限保护：minPixels 取得太小时（例如 8px），1mm 阶梯可能铺满整屏。
    // 此时放宽到 200px 一格，宁可刻度稀疏也不要糊成一片。
    if (step / mmPerViewPixel > kMaxTickPixels && step > magnitude) {
        step = magnitude * 10.0;
    }
    return step;
}

double rulerTickOffsetMm(double mmValue, double scale, const PixelSpacing& spacing) {
    if (scale <= 0.0 || !spacing.isPhysicalValid()) return 0.0;
    return mmValue * scale / spacing.xMillimeters();
}

}  // namespace Geometry
}  // namespace weld::dr