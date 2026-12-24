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

struct Overlay {
    double x1 = 0.0;
    double y1 = 0.0;
    double x2 = 0.0;
    double y2 = 0.0;
    bool hasBox = false;

    QString color = QStringLiteral("#f56c6c");
    QString label;
    bool selected = false;
    bool dashed = false;
    int lineWidth = 2;
    QString textColor = QStringLiteral("#ffffff");
};

// 统一转成 RGB888 的一份拷贝（不共享调用方的像素数据）
QImage qImageToRgb888(const QImage& source);

class ImageView : public QWidget {
    Q_OBJECT

public:
    explicit ImageView(QWidget* parent = nullptr);


    // 设置要显示的图
    void setImage(const QImage& image);
    // 清空图像与叠加层
    void clear();

    // 设置叠加层
    void setOverlays(const QVector<Overlay>& overlays);
    void setSelectedIndex(int index);
    // 关闭后鼠标变箭头（只选中不画框），打开是十字光标
    void setDrawEnabled(bool enabled);

    void setFitOnLoad(bool value);

    // 原图像素尺寸；未加载时宽高都是 0
    QSize imageSize() const;
    // 当前缩放倍率
    double scale() const { return m_scale; }


    // 缩放到刚好放进控件（留一点边距）
    void fitToWindow();
    // 缩放到指定倍率
    void zoomTo(double scale, const QPointF& anchor = QPointF());
    void zoomIn();
    void zoomOut();
    void zoomOriginal();
    void resetView();

    // widget 坐标 → 图像像素坐标
    QPointF toImageCoords(const QPointF& point) const;
    // 图像像素矩形（左上 + 右下）→ widget 矩形
    QRectF toWidgetRect(double x1, double y1, double x2, double y2) const;
    QRectF toWidgetRect(const Overlay& overlay) const;

    // 命中测试
    int hitTest(const QPointF& point) const;

signals:
    // 用户拖出一个矩形（已归一化到图像坐标）时发出
    void boxDrawn(double x1, double y1, double x2, double y2);
    // 单击命中某个叠加矩形，参数是索引，-1 表示没命中
    void boxSelected(int index);
    // 双击命中矩形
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
    // 别把图拖出视口太远，至少留一角可见
    void clampOffset();

    void paintOverlay(QPainter& painter, const Overlay& overlay, bool selected);
    // 标签是否放得下、且不和已画的标签重叠
    bool labelFits(const QRectF& rect) const;
    void paintScaleBar(QPainter& painter);

    QImage m_image;
    QPixmap m_pixmap;
    int m_imageW = 0;
    int m_imageH = 0;

    double m_scale = 1.0;
    QPointF m_offset;

    QVector<Overlay> m_overlays;
    int m_selectedIndex = -1;

    bool m_hasDragStart = false;
    QPointF m_dragStart;
    bool m_hasDraft = false;
    QRectF m_draft;

    QVector<QRectF> m_paintedLabels;

    bool m_drawEnabled = true;
    bool m_fitOnLoad = true;
};

}