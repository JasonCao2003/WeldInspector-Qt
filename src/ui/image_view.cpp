#include "ui/image_view.h"

#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QResizeEvent>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace weld {
namespace {

constexpr double kMinScale = 0.02;
constexpr double kMaxScale = 32.0;
/// fit_to_window 四周留的白边（像素）。
constexpr int kFitMargin = 12;
/// _clamp_offset 允许图拖出视口的量：至少留一角可见。
constexpr double kPanMargin = 40.0;

double clampScale(double value) { return std::max(kMinScale, std::min(value, kMaxScale)); }

}  // namespace

QImage qImageToRgb888(const QImage& source) {
    if (source.isNull()) return {};
    // convertToFormat 在格式相同时返回共享数据的浅拷贝，不额外拷像素；
    // 只有需要真正转换时才走深拷贝。detached() 兜住「浅拷贝 + 共享」，
    // 保证本控件不持有调用方的 buffer。
    QImage out = source.convertToFormat(QImage::Format_RGB888);
    if (out.constBits() == source.constBits()) out = out.copy();
    else out.detach();
    return out;
}

ImageView::ImageView(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(320, 240);
    // 深色背景要透过 paintEvent 的 fillRect 之外的区域（子控件、拖拽高亮）
    setAutoFillBackground(true);
}

// -- 内容 ------------------------------------------------------------------

void ImageView::setImage(const QImage& image) {
    if (image.isNull()) {
        clear();
        return;
    }
    m_image = qImageToRgb888(image);
    m_pixmap = QPixmap::fromImage(m_image);
    m_imageW = m_image.width();
    m_imageH = m_image.height();
    if (m_fitOnLoad) {
        fitToWindow();
    } else {
        clampOffset();
    }
    update();
}

void ImageView::clear() {
    m_image = QImage();
    m_pixmap = QPixmap();
    m_imageW = 0;
    m_imageH = 0;
    m_overlays.clear();
    m_selectedIndex = -1;
    m_hasDraft = false;
    update();
}

void ImageView::setOverlays(const QVector<Overlay>& overlays) {
    m_overlays = overlays;
    update();
}

void ImageView::setSelectedIndex(int index) {
    if (index == m_selectedIndex) return;
    m_selectedIndex = index;
    update();
}

void ImageView::setDrawEnabled(bool enabled) {
    m_drawEnabled = enabled;
    setCursor(enabled ? Qt::CrossCursor : Qt::ArrowCursor);
}

void ImageView::setFitOnLoad(bool value) { m_fitOnLoad = value; }

QSize ImageView::imageSize() const { return QSize(m_imageW, m_imageH); }

// -- 视图变换 --------------------------------------------------------------

void ImageView::fitToWindow() {
    if (m_imageW == 0) return;
    const int availW = std::max(1, width() - kFitMargin * 2);
    const int availH = std::max(1, height() - kFitMargin * 2);
    m_scale = clampScale(std::min(double(availW) / m_imageW, double(availH) / m_imageH));
    center();
}

void ImageView::zoomTo(double scale, const QPointF& anchor) {
    if (m_imageW == 0) return;
    const QPointF anchorPoint =
        anchor.isNull() ? QPointF(width() / 2.0, height() / 2.0) : anchor;
    const double old = m_scale;
    m_scale = clampScale(scale);
    if (m_scale != old) {
        // 让 anchor 下的图像点保持不动
        const QPointF imgPoint((anchorPoint.x() - m_offset.x()) / old,
                               (anchorPoint.y() - m_offset.y()) / old);
        m_offset = QPointF(anchorPoint.x() - imgPoint.x() * m_scale,
                           anchorPoint.y() - imgPoint.y() * m_scale);
        clampOffset();
    }
    update();
}

void ImageView::zoomIn() { zoomTo(m_scale * 1.25); }
void ImageView::zoomOut() { zoomTo(m_scale / 1.25); }
void ImageView::zoomOriginal() { zoomTo(1.0); }
void ImageView::resetView() { fitToWindow(); }

void ImageView::center() {
    if (m_imageW == 0) return;
    m_offset = QPointF((width() - m_imageW * m_scale) / 2.0,
                       (height() - m_imageH * m_scale) / 2.0);
    clampOffset();
}

void ImageView::clampOffset() {
    const double w = m_imageW * m_scale;
    const double h = m_imageH * m_scale;
    const double x = std::min(std::max(m_offset.x(), kPanMargin - w), width() - kPanMargin);
    const double y = std::min(std::max(m_offset.y(), kPanMargin - h), height() - kPanMargin);
    m_offset.setX(x);
    m_offset.setY(y);
}

QPointF ImageView::toImageCoords(const QPointF& point) const {
    return QPointF((point.x() - m_offset.x()) / m_scale,
                   (point.y() - m_offset.y()) / m_scale);
}

QRectF ImageView::toWidgetRect(double x1, double y1, double x2, double y2) const {
    return QRectF(m_offset.x() + x1 * m_scale, m_offset.y() + y1 * m_scale,
                  (x2 - x1) * m_scale, (y2 - y1) * m_scale);
}

QRectF ImageView::toWidgetRect(const Overlay& overlay) const {
    return toWidgetRect(overlay.x1, overlay.y1, overlay.x2, overlay.y2);
}

int ImageView::hitTest(const QPointF& point) const {
    for (int index = m_overlays.size() - 1; index >= 0; --index) {
        const Overlay& overlay = m_overlays.at(index);
        if (!overlay.hasBox) continue;
        if (toWidgetRect(overlay).contains(point)) return index;
    }
    return -1;
}

// -- 事件 ------------------------------------------------------------------

void ImageView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (m_fitOnLoad && m_imageW != 0) {
        fitToWindow();
    } else {
        clampOffset();
    }
}

void ImageView::wheelEvent(QWheelEvent* event) {
    if (m_imageW == 0) return;
    const int delta = event->angleDelta().y();
    if (delta == 0) return;
    const double factor = delta > 0 ? 1.25 : 1.0 / 1.25;
    zoomTo(m_scale * factor, event->position());
    event->accept();
}

void ImageView::mousePressEvent(QMouseEvent* event) {
    if (m_imageW == 0) return;
    const QPointF point = event->position();
    if (event->button() == Qt::LeftButton) {
        if (m_drawEnabled && (event->modifiers() & Qt::AltModifier)) {
            m_hasDragStart = true;
            m_dragStart = point;
            m_hasDraft = true;
            m_draft = QRectF(point, point);
        } else {
            m_selectedIndex = hitTest(point);
            emit boxSelected(m_selectedIndex);
            update();
        }
    } else if (event->button() == Qt::MiddleButton) {
        m_hasDragStart = true;  // 中键拖动平移
        m_dragStart = point;
    }
    event->accept();
}

void ImageView::mouseMoveEvent(QMouseEvent* event) {
    if (m_imageW == 0) return;
    const QPointF point = event->position();
    const Qt::MouseButtons buttons = event->buttons();
    if (m_hasDragStart && (buttons & Qt::MiddleButton)) {
        const QPointF delta(point.x() - m_dragStart.x(), point.y() - m_dragStart.y());
        m_offset += delta;
        m_dragStart = point;
        clampOffset();
        update();
    } else if (m_hasDraft && (buttons & Qt::LeftButton)) {
        m_draft = QRectF(m_dragStart, point).normalized();
        update();
    }
    event->accept();
}

void ImageView::mouseReleaseEvent(QMouseEvent* event) {
    if (m_hasDraft && event->button() == Qt::LeftButton) {
        const QRectF rect = m_draft;
        m_hasDraft = false;
        m_hasDragStart = false;
        const QPointF topLeft = toImageCoords(rect.topLeft());
        const QPointF bottomRight = toImageCoords(rect.bottomRight());
        // 先 clamp 到图内再排序：拖出边界时 rect 已经 normalized 过，
        // 但 clamp 会把越界的边拉回来，排序保证 x1<=x2。
        const double cx1 = std::max(0.0, std::min(topLeft.x(), double(m_imageW)));
        const double cx2 = std::max(0.0, std::min(bottomRight.x(), double(m_imageW)));
        const double cy1 = std::max(0.0, std::min(topLeft.y(), double(m_imageH)));
        const double cy2 = std::max(0.0, std::min(bottomRight.y(), double(m_imageH)));
        const double x1 = std::min(cx1, cx2);
        const double x2 = std::max(cx1, cx2);
        const double y1 = std::min(cy1, cy2);
        const double y2 = std::max(cy1, cy2);
        // 小于 2px 当误触，丢掉。
        if (x2 - x1 >= 2.0 && y2 - y1 >= 2.0) {
            emit boxDrawn(x1, y1, x2, y2);
        }
        update();
    } else if (event->button() == Qt::MiddleButton) {
        m_hasDragStart = false;
    }
    event->accept();
}

void ImageView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && m_imageW != 0) {
        const int index = hitTest(event->position());
        if (index >= 0) {
            emit boxDoubleClicked(index);
        }
    }
    event->accept();
}

// -- 绘制 ------------------------------------------------------------------

void ImageView::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.fillRect(rect(), QColor(QStringLiteral("#0d0d1a")));

    if (m_pixmap.isNull()) {
        painter.setPen(QColor(QStringLiteral("#8a8f98")));
        painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("请先导入图片"));
        painter.end();
        return;
    }

    painter.setRenderHint(QPainter::SmoothPixmapTransform, m_scale < 4.0);
    const QRectF target(m_offset.x(), m_offset.y(), m_imageW * m_scale, m_imageH * m_scale);
    painter.drawPixmap(target, m_pixmap, QRectF(m_pixmap.rect()));

    painter.setRenderHint(QPainter::Antialiasing, true);
    // 先画选中的，保证它的标签在最上层、不会被别人的标签盖住。
    // std::stable_sort 保持其余项的原顺序（与 Python 的 sorted(key=...) 一致）。
    QVector<int> order(m_overlays.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [this](int a, int b) {
        return (a == m_selectedIndex) > (b == m_selectedIndex);
    });
    m_paintedLabels.clear();
    for (int index : order) {
        paintOverlay(painter, m_overlays.at(index), index == m_selectedIndex);
    }

    if (m_hasDraft) {
        painter.setPen(QPen(QColor(QStringLiteral("#f56c6c")), 2, Qt::DashLine));
        painter.drawRect(m_draft);
    }

    paintScaleBar(painter);
    painter.end();
}

void ImageView::paintOverlay(QPainter& painter, const Overlay& overlay, bool selected) {
    if (!overlay.hasBox) return;
    const QRectF rect = toWidgetRect(overlay);
    if (rect.width() <= 0.0 || rect.height() <= 0.0) return;
    const QColor color(overlay.color);
    const int width = overlay.lineWidth > 0 ? overlay.lineWidth : (selected ? 3 : 2);

    QPen pen(color, width);
    if (overlay.dashed) pen.setStyle(Qt::DashLine);
    painter.setPen(pen);
    if (selected) {
        QColor fill = color;
        fill.setAlpha(48);
        painter.fillRect(rect, fill);
    }
    painter.drawRect(rect);

    // 标签要克制：一屏可能叠了几十个高度重叠的框（模型 detections_per_image
    // 默认 100），全画就成了一片糊。规则：选中的永远画；未选中的只有当
    // 框在屏幕上够大（放得下标签）且不与已画标签重叠时才画。
    if (!selected && !labelFits(rect)) return;
    if (overlay.label.isEmpty()) return;
    QString text = overlay.label;
    const QFontMetrics metrics = painter.fontMetrics();
    int textW = metrics.horizontalAdvance(text) + 8;
    const int textH = metrics.height() + 2;
    // 框太窄放不下全名就只留第一段（"0.92 crack" → "0.92"）
    if (rect.width() < textW && !selected) {
        const qsizetype sp = text.indexOf(QLatin1Char(' '));
        if (sp > 0) text = text.left(sp);
        textW = metrics.horizontalAdvance(text) + 8;
    }
    // 标签放在框上方；顶到图像上边缘就放框内
    double boxY = rect.top() - textH;
    if (boxY < 0.0) boxY = rect.top();
    const QRectF labelRect(rect.left(), boxY, textW, textH);
    m_paintedLabels.append(labelRect);
    painter.fillRect(labelRect, color);
    painter.setPen(QPen(QColor(overlay.textColor)));
    painter.drawText(labelRect, Qt::AlignCenter, text);
}

bool ImageView::labelFits(const QRectF& rect) const {
    // 框太小放不下标签时不画
    if (rect.width() < 18.0 || rect.height() < 10.0) return false;
    const QRectF probe(rect.left(), rect.top() - 18.0, 60.0, 16.0);
    for (const QRectF& painted : m_paintedLabels) {
        if (probe.intersects(painted)) return false;
    }
    return true;
}

void ImageView::paintScaleBar(QPainter& painter) {
    if (m_imageW == 0) return;
    // 选一个整数长度，目标约 120px。
    // magnitude 取 10 的幂（用 log10 而不是 f"{raw:e}" 拼字符串反解指数），
    // 再按 1/2/5/10 找第一个不小于 raw 的「好看数」。
    const double targetPx = 120.0;
    const double raw = targetPx / m_scale;
    const int exponent = raw >= 1.0 ? int(std::floor(std::log10(raw))) : 0;
    const double magnitude = std::pow(10.0, std::max(0, exponent));
    double length = magnitude * 10.0;
    const double factors[4] = {1.0, 2.0, 5.0, 10.0};
    for (double factor : factors) {
        const double candidate = magnitude * factor;
        if (candidate >= raw) {
            length = candidate;
            break;
        }
    }

    const double barW = length * m_scale;
    // 太短的条说明 scale 已经放大到「一根 20px 的条代表几千像素」，没参考价值；
    // 太长会盖住画面。都直接不画。
    if (barW < 20.0 || barW > width() * 0.8) return;
    const int x1 = width() - int(barW) - 18;
    const int y1 = height() - 22;
    painter.setPen(QPen(QColor(QStringLiteral("#e6e8eb")), 2));
    painter.drawLine(x1, y1, x1 + int(barW), y1);
    painter.drawLine(x1, y1 - 4, x1, y1 + 4);
    painter.drawLine(x1 + int(barW), y1 - 4, x1 + int(barW), y1 + 4);
    painter.setPen(QPen(QColor(QStringLiteral("#e6e8eb"))));
    painter.drawText(x1, y1 - 6, QStringLiteral("%1 px").arg(int(length)));
}

}  // namespace weld