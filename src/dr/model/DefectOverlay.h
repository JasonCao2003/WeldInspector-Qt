// 缺陷叠加框（AI 检测结果 + 人工复核标记）。
//
// 这是 labelme `Shape` 的**前身**：本 M 阶段只需要「一个矩形 + 类别名 +
// 选中态」，但字段命名刻意与后续的 Shape 对齐（points / label / color），
// 这样 M5 把 DefectOverlay 换成 Shape 时，渲染侧（CanvasOverlayItem）
// 与调用方（DefectPanel）都不用大改。
//
// ⚠️ **坐标一律图像坐标（px）**，不是视图坐标。旋转 / 镜像时
//    ImageCanvas 重排的是像素，叠加框跟着走同一套映射 —— 详见
//    CanvasOverlayItem 的注释。
//
// 本文件属 dr/model：不依赖 Widgets，也不含任何 GDCM 引用。
#pragma once

#include <QColor>
#include <QString>

#include "dr/core/Geometry.h"

namespace weld::dr {

/// 一个叠加框。矩形由两个对角点表示（顺序不敏感）。
struct DefectOverlay {
    /// 图像坐标下的两个对角点（px）。允许 x1 > x2 / y1 > y2。
    QPointF cornerA;
    QPointF cornerB;

    QString label;              ///< 缺陷类别名
    QString label2;            ///< 第二行（如置信度 / 等级）
    QColor color = QColor(0xF5, 0x6C, 0x6C);
    QColor textColor = QColor(0xFF, 0xFF, 0xFF);

    bool selected = false;     ///< 选中态（加粗 + 高亮）
    bool deleted = false;      ///< 已删除：虚线 + 半透明（用于「显示已删除」对照）
    bool overLimit = false;    ///< 超标：换强调色

    /// 不参与显示的过滤标记（类别过滤 / 全局隐藏）。**不是**数据层状态，
    /// 只影响画布：不绘制、不命中、不给把手。
    bool hidden = false;

    /// 归一化后的矩形（宽高非负）。空白对象返回空 QRectF。
    QRectF rect() const { return Geometry::normalized(cornerA, cornerB); }

    bool isNull() const { return rect().isEmpty(); }

    /// 按镜像 / 旋转把两个角点一起搬过去。
    ///
    /// ⚠️ **必须成对搬运**：只搬一个角点会把框翻转成镜像，视觉上
    ///    「框还在，但跑到对角去了」—— 这个 bug 在旋转时极难看出来。
    DefectOverlay transformed(int quarterTurns, bool flipH, bool flipV, int imageWidth,
                              int imageHeight) const;

    /// 按新矩形替换角点（拖拽 / 编辑坐标后调用）。
    void setRect(const QRectF& newRect);

    /// 两个角点是否给定的顺序与 stored 一致（无需内部重排）。
    bool hasArea() const { return !isNull(); }
};

/// 按「超标 / 已删除 / 选中」算出最终显示色。
///
/// 顺序不能变：超标是第一优先级 —— 一条已删除的超标缺陷仍要显示成
/// 「虚线 + 超标色」，这样在「显示已删除」模式下能一眼看出当初删掉的
/// 是哪些超标项。
QColor overlayColor(const DefectOverlay& overlay);

/// 叠加框的线宽（px）。选中态加粗 —— 密集缺陷下细线会看不清选中了谁。
int overlayLineWidth(const DefectOverlay& overlay);

}  // namespace weld::dr