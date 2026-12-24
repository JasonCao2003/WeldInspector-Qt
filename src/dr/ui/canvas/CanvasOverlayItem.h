#pragma once

#include <QGraphicsItem>

#include "dr/model/DefectOverlay.h"

namespace weld::dr {

class CanvasOverlayItem : public QGraphicsItem {
public:
    explicit CanvasOverlayItem(const DefectOverlay& overlay);

    // 更新叠加数据（选中态、颜色）
    void setOverlay(const DefectOverlay& overlay);
    const DefectOverlay& overlay() const { return overlay_; }

    // 所属下标（点击回传用）
    int index() const { return index_; }
    void setIndex(int index) { index_ = index; }

    QRectF boundingRect() const override;
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
               QWidget* widget) override;

    // 命中区域：只算框
    QPainterPath shape() const override;

private:
    DefectOverlay overlay_;
    int index_ = -1;
};

}
