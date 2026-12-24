#pragma once

#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>

#include "dr/core/PixelSpacing.h"

namespace weld::dr {
namespace Geometry {

// 两个图像坐标点之间的像素距离
double lengthPx(const QPointF& from, const QPointF& to);

// 两点间的物理长度
double lengthMm(const QPointF& from, const QPointF& to, const PixelSpacing& spacing,
                bool* outValid = nullptr);

// 矩形面积的物理值
double areaMm2(const QSizeF& sizePx, const PixelSpacing& spacing, bool* outValid = nullptr);

// 圆/圆环的物理面积（像素半径 → mm²）
double circleAreaMm2(double radiusPx, const PixelSpacing& spacing, bool* outValid = nullptr);

// 归一化矩形：任意两点 → 左上右下（宽高非负）
QRectF normalized(const QPointF& anchor, const QPointF& corner);

// 图像坐标 → 视图坐标
QPointF imageToView(const QPointF& imagePoint, double scale, const QPointF& offset = {});

// 视图坐标 → 图像坐标
QPointF viewToImage(const QPointF& viewPoint, double scale, const QPointF& offset = {});

// 逆时针旋转 90° 的 quarters 次（quarters 可为负，等价顺时针）
QPointF rotateQuarter(const QPointF& point, int quarters, int width, int height);

// 水平镜像（沿垂直中轴翻转，即左右互换）
QPointF mirrorHorizontal(const QPointF& point, int width);

// 垂直镜像（沿水平中轴翻转，即上下互换）
QPointF mirrorVertical(const QPointF& point, int height);

// 影像旋转 90° 后的宽高
QSize rotatedSize(int width, int height, int quarters);

// 旋转后的角度归一到 [0, 360) 的 90 的倍数
int normalizeQuarterTurns(int degrees);

// 标尺刻度密度：给定当前缩放与像素间距，返回「好看」的 mm 刻度间隔
double rulerStepMm(double scale, const PixelSpacing& spacing, int minPixels = 80);

// 刻度值 → 刻度线上的屏幕偏移（px）
double rulerTickOffsetMm(double mmValue, double scale, const PixelSpacing& spacing);

}
}