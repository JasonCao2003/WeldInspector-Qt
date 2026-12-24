#include "dr/model/DefectOverlay.h"

#include <QtGlobal>

namespace weld::dr {

DefectOverlay DefectOverlay::transformed(int quarterTurns, bool flipH, bool flipV,
                                          int imageWidth, int imageHeight) const {
    if (isNull()) return *this;

    const auto move = [&](const QPointF& point) {
        QPointF result = point;
        if (quarterTurns != 0) {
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
    if (overlay.overLimit) return QColor(0xEF, 0x44, 0x44);
    if (overlay.deleted) return QColor(0x94, 0xA3, 0xB8);
    return overlay.color;
}

int overlayLineWidth(const DefectOverlay& overlay) {
    return overlay.selected ? 4 : 2;
}

}