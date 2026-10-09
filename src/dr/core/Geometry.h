// 几何换算：视图 ↔ 图像坐标、像素 ↔ 毫米、旋转/镜像。
//
// **全部是纯函数**，不持有状态、不碰界面 —— 这样才能 headless 单测
// （Prompt §5.3 明确要求覆盖非等比 X/Y 间距与旋转后测量两种情况）。
//
// ⚠️ 本文件属 core 层：**不得 include <QtWidgets>**。
#pragma once

#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>

#include "dr/core/PixelSpacing.h"

namespace weld::dr {
namespace Geometry {

/// 两个图像坐标点之间的**像素**距离。
/// @return 单位 px。
double lengthPx(const QPointF& from, const QPointF& to);

/// 两点间的**物理**长度。
///
/// 非等比间距（sx ≠ sy）必须先按各自方向折算，否则斜线长度会算错：
///     dx_mm = dx_px * sx,  dy_mm = dy_px * sy
///
/// @return 单位 mm。间距非法（非正/单位不认识）时退回像素距离，并置
///         `*outValid`（若非空）为 false，让 UI 能提示「间距未标定」。
double lengthMm(const QPointF& from, const QPointF& to, const PixelSpacing& spacing,
                bool* outValid = nullptr);

/// 矩形面积的物理值。
/// @return 单位 mm²。间距非法时返回 0。
double areaMm2(const QSizeF& sizePx, const PixelSpacing& spacing, bool* outValid = nullptr);

/// 圆/圆环的物理面积（像素半径 → mm²）。
double circleAreaMm2(double radiusPx, const PixelSpacing& spacing, bool* outValid = nullptr);

/// 归一化矩形：任意两点 → 左上右下（宽高非负）。
///
/// 拖框时用户从左下往右上拖，直接拿 min/max 就够了，但顺序错乱会让
/// 后续「左上角画标签」全部错位，所以统一在这里收敛。
QRectF normalized(const QPointF& anchor, const QPointF& corner);

/// 图像坐标 → 视图坐标。
/// @param scale 视图缩放（zoom）。
/// @param offset 平移量（视图像素）。
QPointF imageToView(const QPointF& imagePoint, double scale, const QPointF& offset = {});

/// 视图坐标 → 图像坐标。scale <= 0 时返回原点（避免除零）。
QPointF viewToImage(const QPointF& viewPoint, double scale, const QPointF& offset = {});

/// 逆时针旋转 90° 的 `quarters` 次（`quarters` 可为负，等价顺时针）。
///
/// @param width  旋转前的影像宽（px）。
/// @param height 旋转前的影像高（px）。
/// @return 旋转后的图像坐标点。90° 与 270° 会交换宽高。
QPointF rotateQuarter(const QPointF& point, int quarters, int width, int height);

/// 水平镜像（沿垂直中轴翻转，即左右互换）。
QPointF mirrorHorizontal(const QPointF& point, int width);

/// 垂直镜像（沿水平中轴翻转，即上下互换）。
QPointF mirrorVertical(const QPointF& point, int height);

/// 影像旋转 90° 后的宽高。
QSize rotatedSize(int width, int height, int quarters);

/// 旋转后的角度归一到 [0, 360) 的 90 的倍数。
int normalizeQuarterTurns(int degrees);

/// 标尺刻度密度：给定当前缩放与像素间距，返回「好看」的 mm 刻度间隔。
///
/// 用 1/2/5 × 10ⁿ 的阶梯选值，保证相邻刻度在屏幕上间距落在
/// [kMinPixels, kMaxPixels] 区间内 —— 否则会出现「整屏只有 2 条线」
/// 或「密到糊成一片」。
///
/// @param scale    当前视图缩放（zoom）。
/// @param spacing  像素间距。
/// @param minPixels 期望的最小刻度像素间距，默认 80。
double rulerStepMm(double scale, const PixelSpacing& spacing, int minPixels = 80);

/// 刻度值 → 刻度线上的屏幕偏移（px）。
///
/// 与 rulerStepMm 共用同一套判据（isPhysicalValid）。
double rulerTickOffsetMm(double mmValue, double scale, const PixelSpacing& spacing);

}  // namespace Geometry
}  // namespace weld::dr