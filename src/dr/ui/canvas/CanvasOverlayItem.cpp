#include "dr/ui/canvas/CanvasOverlayItem.h"

#include <QPainter>
#include <QStyleOptionGraphicsItem>

namespace weld::dr {
namespace {

constexpr double kHitTolerance = 3.0;

}

CanvasOverlayItem::CanvasOverlayItem(const DefectOverlay& overlay) : overlay_(overlay) {
    setTransform(QTransform());
    setFlag(QGraphicsItem::ItemUsesExtendedStyleOption, false);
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

void CanvasOverlayItem::paint(QPainter* painter, const QStyleOptionGraphicsItem*  ,
                              QWidget*  ) {
    if (overlay_.isNull() || painter == nullptr) return;

    const QRectF rect = overlay_.rect();
    const QColor color = overlayColor(overlay_);

    painter->save();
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
        QPen halo(color.lighter(140), 1, Qt::SolidLine, Qt::RoundCap);
        halo.setCosmetic(true);
        painter->setPen(halo);
        painter->setBrush(QColor(color.red(), color.green(), color.blue(), 40));
        painter->drawRect(rect.adjusted(-2, -2, 2, 2));
    }
    painter->restore();
}

}
