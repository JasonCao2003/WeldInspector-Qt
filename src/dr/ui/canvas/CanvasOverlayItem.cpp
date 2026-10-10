#include "dr/ui/canvas/CanvasOverlayItem.h"

#include <QPainter>
#include <QStyleOptionGraphicsItem>

namespace weld::dr {
namespace {

/// 命中判定的线宽容差（px）—— 细框在低倍率下很难点中。
constexpr double kHitTolerance = 3.0;

}  // namespace

CanvasOverlayItem::CanvasOverlayItem(const DefectOverlay& overlay) : overlay_(overlay) {
    // ⚠️ transform 保持单位阵 —— 绘制坐标即图像坐标（见文件头）。
    setTransform(QTransform());
    setFlag(QGraphicsItem::ItemUsesExtendedStyleOption, false);
    // 拾取由 ImageCanvas 按 Z 序自己做（见其 hitTestOverlay）。
    // 这里关掉 Qt 的鼠标接收，否则点击会先被 item 吞掉、永远传不到画布。
    setAcceptedMouseButtons(Qt::NoButton);
    setZValue(20.0);
}

void CanvasOverlayItem::setOverlay(const DefectOverlay& overlay) {
    overlay_ = overlay;
    prepareGeometryChange();
}

QRectF CanvasOverlayItem::boundingRect() const {
    if (overlay_.isNull()) return {};
    return overlay_.rect().adjusted(-8, -8, 8, 8);
}

QPainterPath CanvasOverlayItem::shape() const {
    QPainterPath path;
    const QRectF rect = overlay_.rect().adjusted(-kHitTolerance, -kHitTolerance, kHitTolerance,
                                                   kHitTolerance);
    if (!rect.isEmpty()) path.addRect(rect);
    return path;
}

void CanvasOverlayItem::paint(QPainter* painter, const QStyleOptionGraphicsItem* /*option*/,
                              QWidget* /*widget*/) {
    if (overlay_.isNull() || painter == nullptr) return;

    const QRectF rect = overlay_.rect();
    const QColor color = overlayColor(overlay_);

    painter->save();
    // ⚠️ cosmetic pen：线宽不随缩放变化。否则放大 8× 时 2px 线变成 16px
    //    黑带、把缺陷糊掉；缩到 10% 时 2px 线变成亚像素、直接消失。
    QPen pen(color, overlayLineWidth(overlay_));
    pen.setCosmetic(true);
    if (overlay_.deleted) {
        pen.setStyle(Qt::DashLine);
        pen.setDashPattern({4.0, 3.0});
    }
    painter->setPen(pen);
    painter->setBrush(Qt::NoBrush);
    painter->drawRect(rect);

    if (overlay_.selected) {
        // 选中态：半透明填充 + 一圈更亮的描边。
        QPen halo(color.lighter(140), 1, Qt::SolidLine, Qt::RoundCap);
        halo.setCosmetic(true);
        painter->setPen(halo);
        painter->setBrush(QColor(color.red(), color.green(), color.blue(), 40));
        painter->drawRect(rect.adjusted(-2, -2, 2, 2));
    }
    painter->restore();
}

}  // namespace weld::dr
