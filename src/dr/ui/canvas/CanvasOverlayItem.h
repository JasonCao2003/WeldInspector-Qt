// 缺陷叠加框的 QGraphicsItem 渲染器。
//
// ⚠️ **不在框上画文字**：类别靠**颜色**区分（与右栏缺陷表「类别」列同色）。
//    以前框上方挂两行文字（类别 + 置信度 / 等级 / 尺寸），密集缺陷时文字
//    互相遮挡，比颜色更糊；文字信息改在右栏表格里看。
//
// ⚠️ **item 存图像坐标，不做 transform。** 绘制用的坐标就是图像坐标，
//    滚动 / 缩放由 QGraphicsView 的 viewTransform 统一处理。叠加框的
//    精度因此不随缩放漂移 —— 这也是「旋转镜像时框跟着像素走」能成立
//    的基础（见 DefectOverlay::transformed）。
#pragma once

#include <QGraphicsItem>

#include "dr/model/DefectOverlay.h"

namespace weld::dr {

class CanvasOverlayItem : public QGraphicsItem {
public:
    explicit CanvasOverlayItem(const DefectOverlay& overlay);

    /// 更新叠加数据（选中态、颜色）。
    void setOverlay(const DefectOverlay& overlay);
    const DefectOverlay& overlay() const { return overlay_; }

    /// 所属下标（点击回传用）。由 ImageCanvas 分配。
    int index() const { return index_; }
    void setIndex(int index) { index_ = index; }

    QRectF boundingRect() const override;
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
               QWidget* widget) override;

    /// 命中区域：**只算框**。
    QPainterPath shape() const override;

private:
    DefectOverlay overlay_;
    int index_ = -1;
};

}  // namespace weld::dr
