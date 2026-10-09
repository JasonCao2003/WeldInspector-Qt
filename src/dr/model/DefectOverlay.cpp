#include "dr/model/DefectOverlay.h"

#include <QtGlobal>

namespace weld::dr {

DefectOverlay DefectOverlay::transformed(int quarterTurns, bool flipH, bool flipV,
                                          int imageWidth, int imageHeight) const {
    if (isNull()) return *this;

    const auto move = [&](const QPointF& point) {
        QPointF result = point;
        if (quarterTurns != 0) {
            // ⚠️ 这里做的是**正向**映射 source → target，与
            //    ImageCanvas::rebuildTransformedImage() 逐像素用的那套
            //    完全一致。早先版本把「反向公式」套在 source 坐标上，
            //    结果叠加框整体偏了 90° —— 尺寸、数量、直方图全都对得上，
            //    只有把框叠在像素上看才发现。
            const int turns = ((quarterTurns % 4) + 4) % 4;
            const int i = qBound(0, int(point.x()), imageWidth - 1);
            const int j = qBound(0, int(point.y()), imageHeight - 1);
            switch (turns) {
                case 1: result = QPointF(double(imageHeight - 1 - j), double(i)); break;
                case 2:
                    result = QPointF(double(imageWidth - 1 - i), double(imageHeight - 1 - j));
                    break;
                case 3: result = QPointF(double(j), double(imageWidth - 1 - i)); break;
                default: result = point; break;
            }
        }
        if (flipH) result = Geometry::mirrorHorizontal(result, imageWidth);
        if (flipV) result = Geometry::mirrorVertical(result, imageHeight);
        return result;
    };

    DefectOverlay out = *this;
    out.cornerA = move(cornerA);
    out.cornerB = move(cornerB);
    return out;
}

void DefectOverlay::setRect(const QRectF& newRect) {
    if (newRect.isEmpty()) {
        cornerA = {};
        cornerB = {};
        return;
    }
    cornerA = newRect.topLeft();
    cornerB = newRect.bottomRight();
}

QColor overlayColor(const DefectOverlay& overlay) {
    // 优先级：超标 > 删除 > 本色。
    // 「显示已删除」模式下已删的超标项仍显示超标色 —— 复核时要能一眼
    // 看出当初删掉了哪些超标项，这是误删自查的主要场景。
    if (overlay.overLimit) return QColor(0xEF, 0x44, 0x44);
    if (overlay.deleted) return QColor(0x94, 0xA3, 0xB8);
    return overlay.color;
}

int overlayLineWidth(const DefectOverlay& overlay) {
    // 密集缺陷（小气孔一片）下 2px 会糊成一片，选中态必须明显更粗。
    return overlay.selected ? 4 : 2;
}

}  // namespace weld::dr