#include "dr/ui/canvas/CanvasOverlayItem.h"

#include <QFontMetrics>
#include <QPainter>
#include <QStyleOptionGraphicsItem>

#include <algorithm>

namespace weld::dr {
namespace {

/// 标签相对框的偏移（px，向框上方）。
constexpr double kLabelGap = 2.0;
/// 标签内边距。
constexpr int kLabelPadding = 3;
/// 标签避让最多下移的次数。
constexpr int kLabelMaxShift = 6;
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

    QRectF rect = overlay_.rect().adjusted(-8, -8, 8, 8);
    // ⚠️ 必须把标签高度计入。漏掉的话 QGraphicsScene 会认为该 item 在
    // 框上方没有内容 —— 表现为「框贴近画布顶部时标签被裁掉」，而且只在
    // 特定位置出现，极难复现。
    const QRectF label = labelRect();
    if (!label.isEmpty()) {
        rect.setTop(std::min(rect.top(), rect.top() - label.height() - kLabelGap - 2.0));
    }
    return rect;
}

QPainterPath CanvasOverlayItem::shape() const {
    QPainterPath path;
    const QRectF rect = overlay_.rect().adjusted(-kHitTolerance, -kHitTolerance, kHitTolerance,
                                                   kHitTolerance);
    if (!rect.isEmpty()) path.addRect(rect);
    // ⚠️ **不含标签**：理由见头文件 shape() 注释。
    return path;
}

QRectF CanvasOverlayItem::labelRect() const {
    if (overlay_.label.isEmpty() && overlay_.label2.isEmpty()) return {};

    QFont font;
    font.setPointSize(8);
    metrics_ = QFontMetrics(font);

    QString text = overlay_.label;
    if (!overlay_.label2.isEmpty()) {
        text += QLatin1Char('\n');
        text += overlay_.label2;
    }
    // 单行优先（类别名短）；超过阈值才换行，避免短名被硬拆两行。
    const int singleLine = metrics_.horizontalAdvance(text);
    if (singleLine <= 160) {
        return QRectF(0, 0, singleLine + 2 * kLabelPadding,
                      metrics_.height() + 2 * kLabelPadding);
    }
    const QRect bounds =
        metrics_.boundingRect(QRect(0, 0, 160, 60), Qt::AlignLeft | Qt::TextWordWrap, text);
    return QRectF(0, 0, bounds.width() + 2 * kLabelPadding, bounds.height() + 2 * kLabelPadding);
}

void CanvasOverlayItem::paintLabel(QPainter* painter, const QPointF& topLeft) const {
    const QRectF base = labelRect();
    if (base.isEmpty() || painter == nullptr) return;

    QRectF rect(topLeft, base.size());

    if (context_ != nullptr) {
        // 与已画过的标签相交就往下挪。
        for (int attempt = 0; attempt < kLabelMaxShift; ++attempt) {
            bool collides = false;
            for (const QRectF& used : context_->painted) {
                if (rect.intersects(used)) {
                    rect.moveTop(rect.top() + rect.height() + 1.0);
                    collides = true;
                    break;
                }
            }
            if (!collides) break;
        }
        // ⚠️ 挪 6 次还撞就**不画**。压上去会让人以为那个标签属于旁边的框，
        //    比少画一个标签危险得多。
        for (const QRectF& used : context_->painted) {
            if (rect.intersects(used)) return;
        }
        context_->painted.append(rect);
    }

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    // 半透明黑底：不透明底会盖住框内的缺陷细节。
    const QColor background = overlay_.deleted ? QColor(0x60, 0x60, 0x60, 0xC0)
                                               : QColor(0x00, 0x00, 0x00, 0xC0);
    painter->setPen(Qt::NoPen);
    painter->setBrush(background);
    painter->drawRect(rect);

    QColor text = overlay_.deleted ? QColor(0xE2, 0xE8, 0xF0) : overlay_.textColor;
    painter->setPen(text);
    const QString text_ = overlay_.label + (overlay_.label2.isEmpty()
                                                ? QString()
                                                : QLatin1Char('\n') + overlay_.label2);
    painter->drawText(rect.adjusted(kLabelPadding, kLabelPadding, -kLabelPadding, -kLabelPadding),
                      Qt::AlignLeft | Qt::TextWordWrap, text_);
    painter->restore();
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

    paintLabel(painter,
               QPointF(rect.left(), rect.top() - labelRect().height() - kLabelGap));
}

}  // namespace weld::dr