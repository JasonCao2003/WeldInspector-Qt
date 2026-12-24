#pragma once

#include <QGraphicsView>
#include <QPixmap>

#include "dr/core/ImageData.h"
#include "dr/core/PixelSpacing.h"
#include "dr/core/WindowLevelLut.h"
#include "dr/model/DefectOverlay.h"
#include "dr/ui/canvas/CanvasOverlayItem.h"

class QGraphicsPixmapItem;
class QGraphicsScene;
class QUndoStack;

namespace weld::dr {

class ImageCanvas : public QGraphicsView {
    Q_OBJECT

public:
    explicit ImageCanvas(QWidget* parent = nullptr);
    ~ImageCanvas() override;


    // 载入影像
    void setImage(const ImageData& image);

    // 清空影像与所有标注
    void clearImage();

    bool hasImage() const { return !image_.isNull(); }
    const ImageData& image() const { return image_; }


    void setWindowLevel(int windowWidth, int windowLevel);
    int windowWidth() const { return lut_.windowWidth(); }
    int windowLevel() const { return lut_.windowLevel(); }
    const WindowLevelLut& lut() const { return lut_; }

    // 用给定 W/L 作为默认并立即应用（DICOM 窗宽窗位初始化）
    void setDefaultWindowLevel(int windowWidth, int windowLevel);

    void setInverted(bool inverted);
    bool isInverted() const { return inverted_; }


    // 顺时针旋转 90°（quarters 可为负 = 逆时针）
    void rotateQuarter(int quarters);

    // 水平镜像（左右翻转）
    void mirrorHorizontal();

    // 垂直镜像（上下翻转）
    void mirrorVertical();

    // 当前累计旋转量（90° 的倍数，逆时针为正），范围 [0, 4)
    int quarterTurns() const { return quarterTurns_; }

    bool isMirroredHorizontally() const { return (mirrorCountHorizontal_ % 2) != 0; }
    bool isMirroredVertically() const { return (mirrorCountVertical_ % 2) != 0; }

    // 变换后的影像尺寸（旋转 90°/270° 时宽高互换）
    QSize transformedSize() const;


    double zoom() const;

    // 设置缩放
    void setZoom(double targetZoom, const QPointF& anchorViewPos = {});

    // 相对缩放（以 anchor 为不动点；不传则以视口中心为不动点）
    void zoomBy(double factor, const QPointF& anchorViewPos = {});

    // 滚轮每格的缩放百分比（15 = 每格 ±15%），钳到 [1, 200]
    void setWheelZoomStepPercent(int percent);
    int wheelZoomStepPercent() const { return wheelZoomStepPercent_; }

    // 自适应窗口：整幅图完整可见，保持宽高比
    void fitToView();

    // 自适应宽度：宽度铺满，高度可滚动
    void fitToWidth();

    // 1:1 像素显示并居中
    void zoomToActualSize();

    // 还原：缩放=1.0、居中、清掉旋转/镜像/反相、W/L 回默认
    void resetView();

    // 显示全图 + W/L 回默认（工具栏「显示全图」）
    void showWholeImage();


    const PixelSpacing& spacing() const { return spacing_; }
    void setSpacing(const PixelSpacing& spacing);

    void setCrosshairVisible(bool visible);
    bool isCrosshairVisible() const { return crosshairVisible_; }

    // 空画布时显示的提示语
    void setEmptyHint(const QString& hint);
    QString emptyHint() const { return emptyHint_; }


    // 设置叠加框（AI 检测结果 + 人工标记）
    void setDefectOverlays(const QVector<DefectOverlay>& overlays);

    // 当前显示中的叠加框（已按旋转 / 镜像映射到当前视图坐标）
    QVector<DefectOverlay> defectOverlays() const;

    // 数据层原始坐标的那一份（未映射）
    QVector<DefectOverlay> sourceDefectOverlays() const { return overlays_; }

    // 选中的叠加框下标；-1 表示未选
    int selectedOverlay() const { return selectedOverlay_; }

    // 选中某个叠加框
    void setSelectedOverlay(int index);

    // 命中测试：图像坐标 → 最上层的叠加框下标；没命中返回 -1
    int hitTestOverlay(const QPointF& imagePos) const;

    // 是否允许拖拽画新框（补录漏检）
    void setOverlayDrawEnabled(bool enabled);
    bool isOverlayDrawEnabled() const { return overlayDrawEnabled_; }

    // 叠加框整体不透明度（0..1）
    void setOverlayOpacity(double opacity);
    double overlayOpacity() const { return overlayOpacity_; }

    // 叠加框数量
    int overlayCount() const { return static_cast<int>(overlays_.size()); }

    enum class ToolMode {
        kInspect,
        kDraw,
        kPan,
    };

    // 当前工具名（状态栏提示用）
    QString toolModeName() const;

    // 设置鼠标工具
    void setToolMode(ToolMode mode);
    ToolMode toolMode() const { return toolMode_; }

    // 恢复默认 W/L（不含几何变换 —— 双击 W/L 不该把用户的旋转也撤掉）
    void resetWindowLevel();


    enum class ResizeHandle {
        kNone,
        kTopLeft,
        kTop,
        kTopRight,
        kRight,
        kBottomRight,
        kBottom,
        kBottomLeft,
        kLeft,
    };

    // 当前鼠标悬停在哪个框上（-1 = 没有）
    int hoveredOverlay() const { return hoveredOverlay_; }

    // 该框当前是否可编辑（已删除的框不给把手）
    bool isOverlayEditable(int index) const;

    // 把第 index 个框的显示矩形（视图坐标）
    QRectF overlayViewRect(int index) const;

    // 当用鼠标悬停在把手 / 框上时的光标形状
    Qt::CursorShape cursorForPosition(const QPointF& imagePos) const;


    // 开关测距
    void setMeasureEnabled(bool enabled);
    bool isMeasureEnabled() const { return measureEnabled_; }

    // 已完成的测距线条数（供状态栏 / 测试）
    int measurementCount() const { return measurements_.size(); }

    // 清空全部测距线（已完成 + 进行中）
    void clearMeasurements();


    struct Measurement {
        QPointF a;
        QPointF b;
        bool operator==(const Measurement& other) const { return a == other.a && b == other.b; }
        bool operator!=(const Measurement& other) const { return !(*this == other); }
    };

    struct ViewState {
        int quarterTurns = 0;
        int mirrorH = 0;
        int mirrorV = 0;
        bool inverted = false;
        int windowWidth = 0;
        int windowLevel = 0;
        double zoom = 1.0;
        QVector<Measurement> measurements;

        bool operator==(const ViewState& other) const;
        bool operator!=(const ViewState& other) const { return !(*this == other); }
    };

    // 抓当前视图状态
    ViewState captureViewState() const;
    // 恢复到某个视图状态（不产生新的撤销条目）
    void restoreViewState(const ViewState& state);

    // 注入撤销栈：测距落线 / 清空会自动进栈
    void setUndoStack(QUndoStack* stack) { undoStack_ = stack; }


    // 视图坐标 → 图像坐标（px）
    QPointF viewToImage(const QPointF& viewPos) const;

    // 图像坐标 → 视图坐标
    QPointF imageToView(const QPointF& imagePos) const;

    // 取图像坐标点的 16bit 原始灰度；越界返回 -1
    int rawValueAtImage(const QPointF& imagePos) const;

    // 当前视图中心对应的图像坐标
    QPointF centerImagePos() const;

signals:
    // 缩放 / W/L 变化
    void viewStateChanged(double zoom, int windowWidth, int windowLevel);

    // 鼠标在图上移动（图像坐标 + 该点原始灰度，-1 表示越界）
    void cursorImageMoved(const QPointF& imagePos, int rawValue);

    // 点中了某个叠加框（图像坐标 + 下标）
    void overlayClicked(const QPointF& imagePos, int index);

    // 叠加框被双击（打开编辑）
    void overlayDoubleClicked(int index);

    // 拖拽画出了新框（补录漏检）
    void overlayDrawn(const QPointF& topLeft, const QPointF& bottomRight);

    // 叠加框被拖动（topLeft / bottomRight 为新位置，图像坐标）
    void overlayMoved(int index, const QPointF& topLeft, const QPointF& bottomRight);

    // 叠加框被缩放（拖把手改了大小）
    void overlayResized(int index, const QPointF& topLeft, const QPointF& bottomRight);

    // 完成一条测距线
    void measurementAdded(double pixelLength);

    // 几何变换（旋转 / 镜像）改变了叠加框坐标
    void overlaysTransformed(int quarterTurns, bool flipHorizontal, bool flipVertical);

    // 选中框上按了 Delete / Backspace（请求软删）
    void overlayDeleteRequested(int index);

    // 向复核页发出撤销或重做请求。
    void undoRequested();
    void redoRequested();

protected:
    void drawForeground(QPainter* painter, const QRectF& rect) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    void buildScene();
    // 按当前 LUT 重算贴图（拖 W/L 时走这里，不重新解码 DICOM）
    void refreshPixmap();
    void centerOnImage();
    // 画布尺寸没变就别重算，避免 resize 风暴里反复建 4096² 贴图
    void scheduleFitAfterResize();

    // 旋转 / 镜像后重建贴图（像素被重排，场景尺寸随之变化）
    void rebuildTransformedImage();

    // 重建全部叠加框 item
    void rebuildOverlayItems();

    // 按当前变换量重算叠加框的显示坐标
    QVector<DefectOverlay> mappedOverlays() const;

    // 橡皮筋预览用的临时框（拖拽画框时显示）
    QRectF rubberBandRect() const;

    // 该给哪个框画把手：悬停优先，其次是选中；-1 = 没有
    int handleTargetIndex() const;

    // 命中测试用：悬停 → 选中 → 光标下那个框，依次兜底
    int handleTargetAt(const QPointF& imagePos) const;

    // 命中哪个缩放把手
    ResizeHandle hitTestHandle(const QPointF& imagePos) const;

    // 按当前编辑状态算出框的预览矩形（图像坐标）
    QRectF editedRect() const;

    // 把某个把手拖到 to 后的新矩形
    static QRectF resizedRect(const QRectF& origin, ResizeHandle handle, const QPointF& to);

    // 在视口坐标系里画选中框的 8 个把手
    void drawResizeHandles(QPainter* painter) const;

    // 按当前工具解释一次鼠标按下
    bool handleToolPress(const QPointF& imagePos, Qt::MouseButton button,
                         Qt::KeyboardModifiers modifiers);
    // 按当前工具解释一次鼠标移动
    void handleToolMove(const QPointF& imagePos);
    // 按当前工具解释一次鼠标释放
    void handleToolRelease(const QPointF& imagePos);

    // 落一条测距线（第二点已确定）
    void finishMeasurement();
    // 画已完成 / 进行中的测距线与长度标签
    void drawMeasurements(QPainter* painter);

    QGraphicsScene* scene_ = nullptr;
    QGraphicsPixmapItem* imageItem_ = nullptr;

    ImageData image_;

    ImageData sourceImage_;

    WindowLevelLut lut_;
    PixelSpacing spacing_;

    QPixmap pixmap_;

    double zoom_ = 1.0;

    int wheelZoomStepPercent_ = 15;

    bool crosshairVisible_ = true;
    QString emptyHint_;
    bool inverted_ = false;

    int quarterTurns_ = 0;
    int mirrorCountHorizontal_ = 0;
    int mirrorCountVertical_ = 0;

    bool transforming_ = false;

    QPointF crosshairPos_;
    bool crosshairInside_ = false;

    bool fittingAfterResize_ = false;

    bool autoFit_ = true;


    QVector<DefectOverlay> overlays_;
    QVector<CanvasOverlayItem*> overlayItems_;
    int selectedOverlay_ = -1;
    bool overlayDrawEnabled_ = false;

    double overlayOpacity_ = 1.0;

    ToolMode toolMode_ = ToolMode::kDraw;

    bool dragging_ = false;
    bool panning_ = false;
    QPointF panStartViewPos_;
    int panStartH_ = 0;
    int panStartV_ = 0;
    bool drawingOverlay_ = false;
    bool movingOverlay_ = false;
    QPointF dragStartImage_;
    QPointF dragCurrentImage_;
    int dragOverlayIndex_ = -1;

    ResizeHandle activeHandle_ = ResizeHandle::kNone;
    QRectF dragOriginRect_;
    int hoveredOverlay_ = -1;

    bool measureEnabled_ = false;
    bool measuring_ = false;
    QPointF measureStartImage_;
    QPointF measureCurrentImage_;
    QVector<Measurement> measurements_;

    QUndoStack* undoStack_ = nullptr;
};

}