// 缺陷叠加框的 QGraphicsItem 渲染器。
//
// 从 ui/image_view.cpp 的 paintOverlay / labelFits 移植而来。移植时**保留**
// 了标签避让：几十个小气孔叠在一起时，不避让的标签会糊成一团黑，
// 而复核的核心动作恰恰是「看清每个缺陷叫什么」。
//
// ⚠️ **item 存图像坐标，不做 transform。** 绘制用的坐标就是图像坐标，
//    滚动 / 缩放由 QGraphicsView 的 viewTransform 统一处理。叠加框的
//    精度因此不随缩放漂移 —— 这也是「旋转镜像时框跟着像素走」能成立
//    的基础（见 DefectOverlay::transformed）。
#pragma once

#include <QFontMetrics>
#include <QGraphicsItem>
#include <QList>

#include "dr/model/DefectOverlay.h"

namespace weld::dr {

/// 跨 item 的标签避让上下文，由 ImageCanvas 拥有并在一帧绘制前清空。
///
/// ⚠️ **必须跨 item**：逐 item 各自避让只能保证「同一个框的两行标签不压」，
///    但密集缺陷时 A 的标签会压住 B 的标签 —— 而那正是最需要看清的情况。
struct OverlayLabelContext {
    QList<QRectF> painted;

    void reset() { painted.clear(); }
};

class CanvasOverlayItem : public QGraphicsItem {
public:
    explicit CanvasOverlayItem(const DefectOverlay& overlay);

    /// 更新叠加数据（选中态、标签变化）。
    void setOverlay(const DefectOverlay& overlay);
    const DefectOverlay& overlay() const { return overlay_; }

    /// 所属下标（点击回传用）。由 ImageCanvas 分配。
    int index() const { return index_; }
    void setIndex(int index) { index_ = index; }

    /// 注入跨 item 的标签避让上下文。由 ImageCanvas 在创建时设置。
    ///
    /// 为空时退化为「只做自身两行之间的避让」，不会崩。
    void setLabelContext(OverlayLabelContext* context) { context_ = context; }

    QRectF boundingRect() const override;
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
               QWidget* widget) override;

    /// 命中区域：**只算框，不含标签**。
    ///
    /// 标签在框上方，若算进 shape()，点在标签上会选中一个框 —— 而密集
    /// 缺陷时标签互相重叠，用户点的是「A 的标签」却选中了「B」。
    QPainterPath shape() const override;

private:
    /// 标签矩形（未做避让）。无标签时返回空矩形。
    QRectF labelRect() const;

    void paintLabel(QPainter* painter, const QPointF& topLeft) const;

    DefectOverlay overlay_;
    int index_ = -1;
    OverlayLabelContext* context_ = nullptr;

    /// 标签尺寸每次都可能变（类别名长度不同），按需重算。
    /// ⚠️ 必须有参构造：QFontMetrics 没有默认构造函数，声明成成员就必须
    ///   在初始化列表里给一个字体。
    mutable QFontMetrics metrics_ = QFontMetrics(QFont());
};

}  // namespace weld::dr