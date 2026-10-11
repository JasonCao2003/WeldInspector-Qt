#include "dr/ui/IconFactory.h"

#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>

#include <cmath>

namespace weld::dr {
namespace {

/// 逻辑网格边长。所有坐标都按这个尺度写，输出时统一缩放。
///
/// ⚠️ 24 而不是 16：16px 下 2px 的描边加上抗锯齿只剩 14px 可用，
///    箭头与三角的细节全糊在一起。24px 画完再缩小到 16 仍可辨认。
constexpr double kGrid = 24.0;

/// 描边宽度（逻辑单位）。
constexpr double kStroke = 1.9;
/// 细描边（虚线框、刻度）。
constexpr double kThin = 1.5;

/// 画一段圆弧箭头。
///
/// @param startAngle 起始角（度，Qt 约定：0° 在 3 点方向，逆时针为正）。
/// @param sweep      扫过角度（度，正 = 逆时针）。
/// @param radius     半径（逻辑单位）。
/// @param headAtEnd  箭头画在圆弧末端（false = 画在起端）。
void drawArcArrow(QPainter* painter, double center, double startAngle, double sweep,
                  double radius, bool headAtEnd) {
    const QRectF box(center - radius, center - radius, radius * 2.0, radius * 2.0);
    // Qt 的 drawArc 角度单位是 1/16 度，且正值为逆时针。
    painter->drawArc(box, int(startAngle * 16), int(sweep * 16));

    // 箭头：接在圆弧的那一端上，沿切线方向。
    const double endAngle = headAtEnd ? (startAngle + sweep) : startAngle;
    const double rad = endAngle * M_PI / 180.0;
    const QPointF tip(center + radius * std::cos(rad), center - radius * std::sin(rad));
    // 切线方向（逆时针为正 → 切向为 (-sin, -cos) 在屏幕坐标里）。
    const double direction = sweep >= 0 ? 1.0 : -1.0;
    const QPointF tangent(-std::sin(rad) * direction, -std::cos(rad) * direction);

    constexpr double head = 3.4;
    constexpr double half = 2.2;
    const QPointF normal(-tangent.y(), tangent.x());
    QPolygonF arrow;
    arrow << tip << (tip - tangent * head + normal * half) << (tip - tangent * head - normal * half);
    painter->setBrush(painter->pen().color());
    painter->drawPolygon(arrow);
    painter->setBrush(Qt::NoBrush);
}

/// 画一个半黑圆（对比度符号）。
void drawHalfFilledCircle(QPainter* painter, double center, double radius) {
    painter->drawEllipse(QPointF(center, center), radius, radius);
    QPainterPath half;
    half.moveTo(center, center - radius);
    half.arcTo(QRectF(center - radius, center - radius, radius * 2, radius * 2), 90, 180);
    half.closeSubpath();
    painter->fillPath(half, painter->pen().color());
}

/// 画一个三角（可填充）。
void drawTriangle(QPainter* painter, const QPointF& a, const QPointF& b, const QPointF& c,
                  bool filled) {
    QPolygonF triangle;
    triangle << a << b << c;
    painter->setBrush(filled ? painter->pen().color() : QBrush(Qt::NoBrush));
    painter->drawPolygon(triangle);
    painter->setBrush(Qt::NoBrush);
}

/// 画一个箭头头部（沿 from → to 方向）。
void drawArrowHead(QPainter* painter, const QPointF& tip, const QPointF& from,
                   double length = 3.2) {
    QPointF direction = tip - from;
    const double norm = std::hypot(direction.x(), direction.y());
    if (norm < 1e-6) return;
    direction /= norm;
    const QPointF normal(-direction.y(), direction.x());
    constexpr double half = 2.0;
    QPolygonF head;
    head << tip << (tip - direction * length + normal * half)
         << (tip - direction * length - normal * half);
    painter->setBrush(painter->pen().color());
    painter->drawPolygon(head);
    painter->setBrush(Qt::NoBrush);
}

// -- 各字形的绘制 ----------------------------------------------------------

/// 自适应大小：四个 L 形取景角标 + 中心矩形。
///
/// ⚠️ 不用「外实框 + 内虚框」。虚线在 24px 缩到 16px 之后只剩 1px 的点，
///    整张图看着像被刮花了；而「角标 + 中心矩形」是取景/适配类图标的
///    通行画法，缩到 16px 仍能一眼认出。
void drawFit(QPainter* painter) {
    // 取景角标
    constexpr double outer = 3.0;
    constexpr double inner = 21.0;
    constexpr double arm = 5.5;
    const QColor color = painter->pen().color();
    painter->setPen(QPen(color, kStroke));

    // 左上
    painter->drawLine(QPointF(outer, outer), QPointF(outer + arm, outer));
    painter->drawLine(QPointF(outer, outer), QPointF(outer, outer + arm));
    // 右上
    painter->drawLine(QPointF(inner, outer), QPointF(inner - arm, outer));
    painter->drawLine(QPointF(inner, outer), QPointF(inner, outer + arm));
    // 左下
    painter->drawLine(QPointF(outer, inner), QPointF(outer + arm, inner));
    painter->drawLine(QPointF(outer, inner), QPointF(outer, inner - arm));
    // 右下
    painter->drawLine(QPointF(inner, inner), QPointF(inner - arm, inner));
    painter->drawLine(QPointF(inner, inner), QPointF(inner, inner - arm));

    // 要被适配进取景框的图像（细描边，不抢角标）
    painter->setPen(QPen(color, kThin));
    painter->drawRect(QRectF(8.0, 8.0, 8.0, 8.0));
}

/// 恢复原图：整圈回旋箭头（缺口在右上）。
void drawReset(QPainter* painter) {
    drawArcArrow(painter, 12.0, 60.0, 300.0, 7.5, true);
}

/// 增加/降低对比度：半黑圆 + ±。
void drawContrast(QPainter* painter, bool increase) {
    drawHalfFilledCircle(painter, 10.8, 6.2);
    // ± 画在右下角。刻意与圆**留出空隙**：贴着圆画会连成一个 Q，
    // 24px 下看不出那是个加号。
    const double cx = 19.4;
    const double cy = 19.4;
    constexpr double arm = 2.8;
    painter->drawLine(QPointF(cx - arm, cy), QPointF(cx + arm, cy));
    if (increase) {
        painter->drawLine(QPointF(cx, cy - arm), QPointF(cx, cy + arm));
    }
}

/// 正负片：对角分色的方块（一半填充）。
void drawInvert(QPainter* painter) {
    const QRectF box(3.5, 3.5, 17.0, 17.0);
    painter->drawRect(box);

    QPainterPath half;
    half.moveTo(box.topLeft());
    half.lineTo(box.topRight());
    half.lineTo(box.bottomLeft());
    half.closeSubpath();
    painter->fillPath(half, painter->pen().color());
}

/// 左右翻转：竖虚线轴 + 左右相向三角。
void drawMirror(QPainter* painter) {
    QPen dashed(painter->pen().color(), kThin);
    dashed.setStyle(Qt::DashLine);
    painter->setPen(dashed);
    painter->drawLine(QPointF(12.0, 3.0), QPointF(12.0, 21.0));

    painter->setPen(QPen(painter->pen().color(), kStroke));
    // 左侧实心三角（指向轴），右侧空心三角（背离轴）。
    drawTriangle(painter, QPointF(9.0, 6.5), QPointF(9.0, 17.5), QPointF(2.5, 12.0), true);
    drawTriangle(painter, QPointF(15.0, 6.5), QPointF(15.0, 17.5), QPointF(21.5, 12.0), false);
}

/// 旋转：圆弧箭头 + **中心小方框**。
///
/// ⚠️ 中心方框不是为了好看。圆弧箭头这个形状同时被「恢复原图」用着，
///    单看一个 C 形箭头，根本分不出「重置视图」和「旋转图片」——
///    而这两个按钮的后果完全不同（一个会丢窗宽窗位，一个不会）。
///    加一个被旋转的**矩形**是旋转类图标的通行画法：有矩形 = 转的是图像，
///    没矩形 = 转的是视图。
///
/// @param clockwise 顺时针方向。逆时针对整个图形做水平镜像即可得到。
void drawRotate(QPainter* painter, bool clockwise) {
    if (!clockwise) {
        painter->save();
        painter->translate(kGrid, 0.0);
        painter->scale(-1.0, 1.0);
        drawRotate(painter, true);
        painter->restore();
        return;
    }

    // 圆弧半径比「恢复原图」大一圈，给中心的方框让出位置。
    drawArcArrow(painter, 12.0, 130.0, -285.0, 8.6, true);

    // 被旋转的矩形。用细描边，免得抢了箭头的视线。
    painter->setPen(QPen(painter->pen().color(), kThin));
    painter->drawRect(QRectF(9.0, 9.0, 6.0, 6.0));
}

/// DICOM 图元数据：吊牌（带孔的标签）。
void drawTags(QPainter* painter) {
    const QPointF tip(3.0, 11.0);
    QPolygonF tag;
    tag << tip << QPointF(11.0, 3.0) << QPointF(21.0, 3.0) << QPointF(21.0, 13.0)
        << QPointF(13.0, 21.0);
    painter->drawPolygon(tag);
    // 吊孔
    painter->setBrush(QColor(painter->pen().color()));
    painter->drawEllipse(QPointF(7.2, 8.0), 1.6, 1.6);
    painter->setBrush(Qt::NoBrush);
}

/// 另存为：向下箭头 + 托盘。
void drawExportImage(QPainter* painter) {
    // 托盘（U 形）：左右两条竖线 + 底横线，开口朝上。
    painter->drawLine(QPointF(4.0, 13.5), QPointF(4.0, 20.0));
    painter->drawLine(QPointF(20.0, 13.5), QPointF(20.0, 20.0));
    painter->drawLine(QPointF(4.0, 20.0), QPointF(20.0, 20.0));
    // 向下箭头
    painter->drawLine(QPointF(12.0, 3.0), QPointF(12.0, 14.5));
    drawArrowHead(painter, QPointF(12.0, 15.5), QPointF(12.0, 3.0), 3.4);
}

/// 拖动画布：四向箭头。
void drawPan(QPainter* painter) {
    const QPointF center(12.0, 12.0);
    constexpr double arm = 7.5;
    painter->drawLine(center - QPointF(arm, 0), center + QPointF(arm, 0));
    painter->drawLine(center - QPointF(0, arm), center + QPointF(0, arm));
    drawArrowHead(painter, center + QPointF(arm + 1.6, 0), center, 3.0);
    drawArrowHead(painter, center - QPointF(arm + 1.6, 0), center, 3.0);
    drawArrowHead(painter, center + QPointF(0, arm + 1.6), center, 3.0);
    drawArrowHead(painter, center - QPointF(0, arm + 1.6), center, 3.0);
}

/// 框选区域：虚线框 + 起手十字。
void drawDrawBox(QPainter* painter) {
    QPen dashed(painter->pen().color(), kThin);
    dashed.setStyle(Qt::DashLine);
    painter->setPen(dashed);
    painter->drawRect(QRectF(4.0, 4.0, 16.0, 16.0));

    // 左上角的起手十字 —— 表示「从这里按下开始拖」。
    painter->setPen(QPen(painter->pen().color(), kStroke));
    painter->drawLine(QPointF(4.0, 0.5), QPointF(4.0, 7.5));
    painter->drawLine(QPointF(0.5, 4.0), QPointF(7.5, 4.0));
}

/// 直尺：带刻度。
void drawRuler(QPainter* painter) {
    // 高度取 12 而不是 10：24px 缩到 16px 时，10 高的尺身只剩 ~6px，
    // 刻度线与上下边框糊成一团。
    const QRectF box(2.0, 6.0, 20.0, 12.0);
    painter->setPen(QPen(painter->pen().color(), kThin));
    painter->drawRect(box);
    painter->setPen(QPen(painter->pen().color(), 1.3));
    // 长 / 短刻度交替：读起来才像尺子，等长的刻度看着像栅栏。
    for (int i = 1; i <= 7; ++i) {
        const double x = box.left() + box.width() * i / 8.0;
        const double length = (i % 2 == 0) ? 5.5 : 3.0;
        painter->drawLine(QPointF(x, box.top()), QPointF(x, box.top() + length));
    }
}

/// 间距标定：尺寸线（两端箭头 + 两条竖向端线）。
///
/// ⚠️ 不能复用直尺（kRuler）：直尺是「在图上量距离」的工具，标定是「量一段
///    已知长度反算 mm/px」。两者语义不同，图标也必须能一眼分开 ——
///    尺寸线（箭头夹住的线段）是工程图里「标注长度」的通行画法。
void drawCalibrate(QPainter* painter) {
    constexpr double y = 12.0;
    constexpr double left = 4.0;
    constexpr double right = 20.0;
    // 两端端线：读作「量的是这两点之间的距离」。
    painter->drawLine(QPointF(left, 6.0), QPointF(left, 18.0));
    painter->drawLine(QPointF(right, 6.0), QPointF(right, 18.0));
    // 尺寸线 + 双向箭头。
    painter->drawLine(QPointF(left, y), QPointF(right, y));
    drawArrowHead(painter, QPointF(left, y), QPointF(right, y), 3.0);
    drawArrowHead(painter, QPointF(right, y), QPointF(left, y), 3.0);
}

}  // namespace

QPixmap IconFactory::render(Glyph glyph, int size, const QColor& color) {
    if (size < 4) size = 4;

    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    // 统一缩放到 24 逻辑网格。用 uniform scale + 居中，非方形尺寸也不走形。
    const double scale = double(size) / kGrid;
    painter.scale(scale, scale);

    QPen pen(color, kStroke);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);

    switch (glyph) {
        case Glyph::kFit: drawFit(&painter); break;
        case Glyph::kReset: drawReset(&painter); break;
        case Glyph::kContrastUp: drawContrast(&painter, true); break;
        case Glyph::kContrastDown: drawContrast(&painter, false); break;
        case Glyph::kInvert: drawInvert(&painter); break;
        case Glyph::kMirrorHorizontal: drawMirror(&painter); break;
        case Glyph::kRotateCcw: drawRotate(&painter, false); break;
        case Glyph::kRotateCw: drawRotate(&painter, true); break;
        case Glyph::kTags: drawTags(&painter); break;
        case Glyph::kExportImage: drawExportImage(&painter); break;
        case Glyph::kPan: drawPan(&painter); break;
        case Glyph::kDrawBox: drawDrawBox(&painter); break;
        case Glyph::kRuler: drawRuler(&painter); break;
        case Glyph::kCalibrate: drawCalibrate(&painter); break;
    }

    painter.end();
    return pixmap;
}

QIcon IconFactory::make(Glyph glyph, const QColor& color) {
    QIcon icon;

    // ⚠️ 必须准备 Disabled 状态的 pixmap。只给 Normal 的话，Qt 会自己
    //    把彩色图标去饱和做灰 —— 而我们画的是**单色线稿**，去饱和之后
    //    与 Normal 几乎没差别，用户看不出按钮是禁用的。
    QColor disabled = color;
    disabled.setAlpha(90);

    for (int size : {16, 24, 32}) {
        icon.addPixmap(render(glyph, size, color), QIcon::Normal);
        icon.addPixmap(render(glyph, size, disabled), QIcon::Disabled);
    }
    return icon;
}

}  // namespace weld::dr