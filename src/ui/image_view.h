// 图像显示控件：缩放 / 平移 / 叠加绘制。
//
// 对应 Python 版 weldinspector/ui/image_view.py，行为逐条对齐。
// 三处页面都要显示图和框（智能评片、人工复查、历史任务详情），所以抽一个
// 共用控件。坐标系始终是**原图像素**：鼠标事件先经 widget → image 反变换
// 拿到像素坐标，绘制时再 image → widget 正变换，这样缩放到任何倍率都不用
// 改业务代码。
//
// ⚠️ C++ 版不接 PIL：整条链路里图已经是解码好的 QImage（core/decode.h），
//    所以 setImage() 直接收 QImage。省掉 Python 版 pil_to_qimage 那次
//    RGB 转换拷贝。
//
// ⚠️ 叠加层从 Python 的 list[dict] 换成强类型 struct Overlay：字段名在
//    编译期就能查出来，缺字段不需要 .get() 兜默认值。
#pragma once

#include <QImage>
#include <QPixmap>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QVector>
#include <QWidget>

namespace weld {

/// 一个叠加矩形。图像像素坐标（左上 + 右下，含端点）。
struct Overlay {
    double x1 = 0.0;
    double y1 = 0.0;
    double x2 = 0.0;
    double y2 = 0.0;
    /// hasBox=false 的项只占位不画（等价 Python 侧 dict 里没有 "box"）。
    bool hasBox = false;

    QString color = QStringLiteral("#f56c6c");
    QString label;
    bool selected = false;
    bool dashed = false;
    int lineWidth = 2;
    QString textColor = QStringLiteral("#ffffff");
};

/// 统一转成 RGB888 的一份**拷贝**（不共享调用方的像素数据）。
///
/// 推理路径上图的格式五花八门（PNG8/灰度/带 alpha），但 QPixmap::fromImage
/// 对带 alpha 的图会按 alpha 做一次隐式合成，深色背景图会被压暗。这里先
/// 摊平成 RGB888 再缓存，行为与 Python 版 pil_to_qimage 一致。
QImage qImageToRgb888(const QImage& source);

/// 可缩放平移的图像视图，支持叠加矩形。
class ImageView : public QWidget {
    Q_OBJECT

public:
    explicit ImageView(QWidget* parent = nullptr);

    // -- 内容 ------------------------------------------------------------

    /// 设置要显示的图。isNull() 等价于 Python 侧的 None，会走 clear()。
    void setImage(const QImage& image);
    /// 清空图像与叠加层。
    void clear();

    /// 设置叠加层。
    void setOverlays(const QVector<Overlay>& overlays);
    void setSelectedIndex(int index);
    /// 关闭后鼠标变箭头（只选中不画框），打开是十字光标。
    void setDrawEnabled(bool enabled);

    void setFitOnLoad(bool value);

    /// 原图像素尺寸；未加载时宽高都是 0。
    QSize imageSize() const;
    /// 当前缩放倍率。
    double scale() const { return m_scale; }

    // -- 视图变换 --------------------------------------------------------

    /// 缩放到刚好放进控件（留一点边距）。
    void fitToWindow();
    /// 缩放到指定倍率。anchor 是保持不动的 widget 坐标点。
    void zoomTo(double scale, const QPointF& anchor = QPointF());
    void zoomIn();
    void zoomOut();
    void zoomOriginal();
    void resetView();

    /// widget 坐标 → 图像像素坐标。
    QPointF toImageCoords(const QPointF& point) const;
    /// 图像像素矩形（左上 + 右下）→ widget 矩形。
    QRectF toWidgetRect(double x1, double y1, double x2, double y2) const;
    QRectF toWidgetRect(const Overlay& overlay) const;

    /// 命中测试。返回 overlay 索引，-1 表示没命中。
    ///
    /// 倒序遍历：后画的（列表里更靠后的）优先，符合「上层压下层」的直觉。
    int hitTest(const QPointF& point) const;

signals:
    /// 用户拖出一个矩形（已归一化到图像坐标）时发出。
    void boxDrawn(double x1, double y1, double x2, double y2);
    /// 单击命中某个叠加矩形，参数是索引，-1 表示没命中。
    void boxSelected(int index);
    /// 双击命中矩形。
    void boxDoubleClicked(int index);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void center();
    /// 别把图拖出视口太远，至少留一角可见。
    void clampOffset();

    void paintOverlay(QPainter& painter, const Overlay& overlay, bool selected);
    /// 标签是否放得下、且不和已画的标签重叠。
    bool labelFits(const QRectF& rect) const;
    void paintScaleBar(QPainter& painter);

    QImage m_image;      ///< 原图像素数据（RGB888 拷贝）
    QPixmap m_pixmap;    ///< 画的时候用缓存的 pixmap，省得每次 paint 都转换
    int m_imageW = 0;
    int m_imageH = 0;

    double m_scale = 1.0;
    QPointF m_offset;    ///< 图像左上角在 widget 里的位置

    QVector<Overlay> m_overlays;
    int m_selectedIndex = -1;

    bool m_hasDragStart = false;
    QPointF m_dragStart;
    bool m_hasDraft = false;
    QRectF m_draft;

    /// 本次绘制已占用的标签区域，用于避让（见 labelFits）。
    QVector<QRectF> m_paintedLabels;

    bool m_drawEnabled = true;
    bool m_fitOnLoad = true;
};

}  // namespace weld