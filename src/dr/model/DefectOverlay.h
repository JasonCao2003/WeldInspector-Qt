#pragma once

#include <QColor>
#include <QString>

#include "dr/core/Geometry.h"

namespace weld::dr {

struct DefectOverlay {
    QPointF cornerA;
    QPointF cornerB;

    QString label;
    QString label2;
    QColor color = QColor(0xF5, 0x6C, 0x6C);
    QColor textColor = QColor(0xFF, 0xFF, 0xFF);

    bool selected = false;
    bool deleted = false;
    bool overLimit = false;

    bool hidden = false;

    // 归一化后的矩形（宽高非负）
    QRectF rect() const { return Geometry::normalized(cornerA, cornerB); }

    bool isNull() const { return rect().isEmpty(); }

    // 按镜像 / 旋转把两个角点一起搬过去
    DefectOverlay transformed(int quarterTurns, bool flipH, bool flipV, int imageWidth,
                              int imageHeight) const;

    // 按新矩形替换角点（拖拽 / 编辑坐标后调用）
    void setRect(const QRectF& newRect);

    // 两个角点是否给定的顺序与 stored 一致（无需内部重排）
    bool hasArea() const { return !isNull(); }
};

// 按「超标 / 已删除 / 选中」算出最终显示色
QColor overlayColor(const DefectOverlay& overlay);

// 叠加框的线宽（px）
int overlayLineWidth(const DefectOverlay& overlay);

}