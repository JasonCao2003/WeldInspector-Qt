// 图像画布（QGraphicsView 子类）—— 评片软件的核心控件。
//
// 场景分层（Z 值即绘制顺序，Prompt §3.3）：
//     0  底图        —— 16bit 经 LUT 映射出来的 8bit QImage
//     20 标注
//     30 十字光标
//
// ⚠️ **所有标注几何一律存图像坐标**，缩放只改 view 的 transform。
// 反过来（存视图坐标、绘制时反算）在连续缩放后会累积浮点误差，
// 放大到 800% 时标注框会肉眼可见地「歪」。
//
// ⚠️ **本文件不得直接调 DCMTK/GDCM API。** 解码在 io/DicomLoader 里做。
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

    // -- 影像 --------------------------------------------------------------

    /// 载入影像。会重建 LUT 默认值并刷新显示。
    ///
    /// 传空影像即「清空画布」（M1 的初始状态）。
    void setImage(const ImageData& image);

    /// 清空影像与所有标注。
    void clearImage();

    bool hasImage() const { return !image_.isNull(); }
    const ImageData& image() const { return image_; }

    // -- 窗宽窗位 ----------------------------------------------------------

    void setWindowLevel(int windowWidth, int windowLevel);
    int windowWidth() const { return lut_.windowWidth(); }
    int windowLevel() const { return lut_.windowLevel(); }
    const WindowLevelLut& lut() const { return lut_; }

    /// 用给定 W/L 作为**默认**并立即应用（DICOM 窗宽窗位初始化）。
    ///
    /// 与 setWindowLevel() 的区别：它同时改**默认** —— 之后「恢复原图」
    /// （resetView / resetWindowLevel）回到的是这一档，而不是直方图默认。
    void setDefaultWindowLevel(int windowWidth, int windowLevel);

    void setInverted(bool inverted);
    bool isInverted() const { return inverted_; }

    // -- 几何变换（旋转 / 镜像）---------------------------------------------

    /// 顺时针旋转 90°（`quarters` 可为负 = 逆时针）。
    ///
    /// 旋转的是**图像本身**（重新映射 LUT 后的像素），不是 view 的
    /// transform —— 因为标注几何存的是图像坐标（见文件头），旋转 view
    /// 会让标注与像素对不上。反过来，重采样像素时必须同步旋转每个标注的
    /// 点，两件事由 MainWindow 一起做。
    void rotateQuarter(int quarters);

    /// 水平镜像（左右翻转）。
    void mirrorHorizontal();

    /// 垂直镜像（上下翻转）。
    void mirrorVertical();

    /// 当前累计旋转量（90° 的倍数，逆时针为正），范围 [0, 4)。
    int quarterTurns() const { return quarterTurns_; }

    bool isMirroredHorizontally() const { return (mirrorCountHorizontal_ % 2) != 0; }
    bool isMirroredVertically() const { return (mirrorCountVertical_ % 2) != 0; }

    /// 变换后的影像尺寸（旋转 90°/270° 时宽高互换）。
    QSize transformedSize() const;

    // -- 视图变换 ----------------------------------------------------------

    double zoom() const;

    /// 设置缩放。
    /// @param zoom        目标倍率，内部钳到 [0.10, 8.0]。
    /// @param anchorViewPos 缩放不动点（视图像素）。传空则用视口中心。
    ///
    /// ⚠️ 参数名**不能**叫 `zoom`：它会遮住成员函数 `zoom()`。
    void setZoom(double targetZoom, const QPointF& anchorViewPos = {});

    /// 相对缩放（以 anchor 为不动点；不传则以视口中心为不动点）。
    void zoomBy(double factor, const QPointF& anchorViewPos = {});

    /// 滚轮每格的缩放百分比（15 = 每格 ±15%），钳到 [1, 200]。
    ///
    /// 由「设置 → 界面」的「缩放步长」持久化控制。默认 15% —— 老值是
    /// 1.0015（每格 0.15%），滚半天看不出变化。
    void setWheelZoomStepPercent(int percent);
    int wheelZoomStepPercent() const { return wheelZoomStepPercent_; }

    /// 自适应窗口：整幅图完整可见，保持宽高比。
    void fitToView();

    /// 自适应宽度：宽度铺满，高度可滚动。
    void fitToWidth();

    /// 1:1 像素显示并居中。
    void zoomToActualSize();

    /// 还原：缩放=1.0、居中、清掉旋转/镜像/反相、W/L 回默认。
    void resetView();

    /// 显示全图 + W/L 回默认（工具栏「显示全图」）。
    void showWholeImage();

    // -- 间距与显示 --------------------------------------------------------

    const PixelSpacing& spacing() const { return spacing_; }
    void setSpacing(const PixelSpacing& spacing);

    void setCrosshairVisible(bool visible);
    bool isCrosshairVisible() const { return crosshairVisible_; }

    /// 空画布时显示的提示语。
    ///
    /// ⚠️ 由**页面**注入，不在画布里写死。画布不知道用户是从哪进来的
    ///    ——「人工复核」的下一步是回「智能评片 / 历史任务」选片，
    ///    而同一个画布将来若被别的页面复用，提示语完全不同。
    ///    写死的结果是提示里出现一个已经不存在的东西
    ///    （「人工复核」曾有一句「请从影像列表中选择一张」，而那个列表后来
    ///    被删掉了 —— 提示语指着不存在的东西，比不提示更糟。）
    void setEmptyHint(const QString& hint);
    QString emptyHint() const { return emptyHint_; }

    // -- 缺陷叠加框 --------------------------------------------------------

    /// 设置叠加框（AI 检测结果 + 人工标记）。
    ///
    /// **会按当前的旋转 / 镜像重新映射坐标**，所以几何变换后必须重设
    /// ——或者由本类记住变换量，下次 setDefectOverlays() 自动跟着搬。
    void setDefectOverlays(const QVector<DefectOverlay>& overlays);

    /// 当前**显示中**的叠加框（已按旋转 / 镜像映射到当前视图坐标）。
    ///
    /// ⚠️ 这不是传进来的那一份 —— 传进来的存的是**原始图像坐标**。
    ///    两者在旋转 / 镜像后不一样，返回错的那份会让调用方拿到「框还在
    ///    老位置」的结论。
    QVector<DefectOverlay> defectOverlays() const;

    /// 数据层原始坐标的那一份（未映射）。仅供断言 / 持久化用。
    QVector<DefectOverlay> sourceDefectOverlays() const { return overlays_; }

    /// 选中的叠加框下标；-1 表示未选。
    int selectedOverlay() const { return selectedOverlay_; }

    /// 选中某个叠加框。索引越界自动退回 -1。
    void setSelectedOverlay(int index);

    /// 命中测试：图像坐标 → 最上层的叠加框下标；没命中返回 -1。
    ///
    /// ⚠️ 反向遍历（Z 值从大到小），与 ui/image_view.cpp 的 hitTest 同理：
    ///    密集缺陷时后画的框在上面，点它就该选它。
    int hitTestOverlay(const QPointF& imagePos) const;

    /// 是否允许拖拽画新框（补录漏检）。关闭时鼠标只用于平移 / W/L。
    void setOverlayDrawEnabled(bool enabled);
    bool isOverlayDrawEnabled() const { return overlayDrawEnabled_; }

    /// 叠加框整体不透明度（0..1）。密集缺陷时调低便于看底图。
    void setOverlayOpacity(double opacity);
    double overlayOpacity() const { return overlayOpacity_; }

    /// 叠加框数量。
    int overlayCount() const { return static_cast<int>(overlays_.size()); }

    /// 当前鼠标工具。
    ///
    /// ⚠️ 只有这三个。裁剪工具栏时删掉了橡皮擦 / 窗宽窗位 / 放大镜 /
    ///    吸管 / 电子黑度计 / 长度 / 局部窗宽窗位 —— 它们的按钮都不在了，
    ///    枚举里留着「永远设不到」的取值就是向读代码的人谎报能力。
    ///    要恢复某个工具，连同它的按钮一起加回来。
    enum class ToolMode {
        kInspect,  ///< 只看 / 选中，不改数据
        kDraw,     ///< 拖拽画新框（「框选区域」）
        kPan,      ///< 拖拽平移（「拖动画布」）
    };

    /// 当前工具名（状态栏提示用）。
    QString toolModeName() const;

    /// 设置鼠标工具。切换工具会**清掉进行中的拖拽**，避免松手时把上一个
    /// 工具的拖拽结果误提交。
    void setToolMode(ToolMode mode);
    ToolMode toolMode() const { return toolMode_; }

    /// 恢复默认 W/L（不含几何变换 —— 双击 W/L 不该把用户的旋转也撤掉）。
    void resetWindowLevel();

    // -- 叠加框的拖动与缩放 ------------------------------------------------
    //
    // 交互约定（与 labelme / 常见图像标注工具一致）：
    //   * 鼠标移到框上       → 光标变成「四向移动」，按下即拖动整框
    //   * 鼠标移到框的角/边  → 光标变成对应方向的缩放光标，按下即改大小
    //   * 角=两个方向同时改，边=只改一个方向
    //
    // ⚠️ 把手的命中容差按**视口像素**算，不按图像坐标。图像坐标下 8px 的
    //    容差，在放大到 8× 时会缩成 1 个屏幕像素 —— 根本抓不住；
    //    反过来在缩到 0.1× 时会放大成 80px —— 整张图都是把手。

    /// 缩放把手的方位。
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

    /// 当前鼠标悬停在哪个框上（-1 = 没有）。
    int hoveredOverlay() const { return hoveredOverlay_; }

    /// 该框当前是否可编辑（已删除的框不给把手）。
    bool isOverlayEditable(int index) const;

    /// 把第 index 个框的显示矩形（视图坐标）。
    QRectF overlayViewRect(int index) const;

    /// 当用鼠标悬停在把手 / 框上时的光标形状。供测试断言。
    Qt::CursorShape cursorForPosition(const QPointF& imagePos) const;

    // -- 像素间距标定（Prompt §4.1 第 21 项）-------------------------------
    //
    // ⚠️ 做成「一次性模态」而不是一个 ToolMode。它是被属性面板「间距标定」
    //    按钮触发的**单次**动作：拉完一条线就结束，不需要用户再去切工具。
    //    做成 ToolMode 的话，用户拉完线忘了切回来，之后每拖一下都在
    //    画标定线；而且工具栏上并没有这个工具的位置（用户定的 13 项里没有）。

    /// 进入标定模式：下一次拖拽结束后发出 spacingCalibrationLineDrawn，
    /// 并自动退出。标定期间鼠标是十字、画布上会画出线与实时像素长度。
    void beginSpacingCalibration();

    /// 退出标定模式（未完成也算，不发信号）。
    void cancelSpacingCalibration();

    bool isCalibratingSpacing() const { return calibratingSpacing_; }

    // -- 图上测距（直尺）---------------------------------------------------
    //
    // 交互：点第一个点 → 移动鼠标实时预览 → 再点第二个点，落一条测距线。
    // 可累计多条；右键清空。长度用当前像素间距换算成 mm，未标定时显示 px。
    //
    // ⚠️ 测距线只画在画布上，**不落库**；换图 / 旋转 / 镜像时清空
    //    （它们是临时的看图辅助，不是评定数据）。

    /// 开关测距。关闭时取消**进行中**的那条，已完成的保留。
    void setMeasureEnabled(bool enabled);
    bool isMeasureEnabled() const { return measureEnabled_; }

    /// 已完成的测距线条数（供状态栏 / 测试）。
    int measurementCount() const { return measurements_.size(); }

    /// 清空全部测距线（已完成 + 进行中）。会进撤销栈（若已注入）。
    void clearMeasurements();

    // -- 视图状态快照（撤销 / 重做用）--------------------------------------

    /// 一条测距线（图像坐标）。
    struct Measurement {
        QPointF a;
        QPointF b;
        bool operator==(const Measurement& other) const { return a == other.a && b == other.b; }
        bool operator!=(const Measurement& other) const { return !(*this == other); }
    };

    /// 可撤销的「视图 + 测距」状态。旋转 / 镜像 / 反相 / 窗宽窗位 / 缩放 / 测距线。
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

    /// 抓当前视图状态。
    ViewState captureViewState() const;
    /// 恢复到某个视图状态（不产生新的撤销条目）。
    void restoreViewState(const ViewState& state);

    /// 注入撤销栈：测距落线 / 清空会自动进栈。
    void setUndoStack(QUndoStack* stack) { undoStack_ = stack; }

    // -- 坐标换算 ----------------------------------------------------------

    /// 视图坐标 → 图像坐标（px）。
    QPointF viewToImage(const QPointF& viewPos) const;

    /// 图像坐标 → 视图坐标。
    QPointF imageToView(const QPointF& imagePos) const;

    /// 取图像坐标点的 16bit 原始灰度；越界返回 -1。
    int rawValueAtImage(const QPointF& imagePos) const;

    /// 当前视图中心对应的图像坐标。
    QPointF centerImagePos() const;

signals:
    /// 缩放 / W/L 变化。状态栏与画布叠加信息都靠它刷新。
    void viewStateChanged(double zoom, int windowWidth, int windowLevel);

    /// 鼠标在图上移动（图像坐标 + 该点原始灰度，-1 表示越界）。
    void cursorImageMoved(const QPointF& imagePos, int rawValue);

    /// 点中了某个叠加框（图像坐标 + 下标）。
    void overlayClicked(const QPointF& imagePos, int index);

    /// 叠加框被双击（打开编辑）。
    void overlayDoubleClicked(int index);

    /// 拖拽画出了新框（补录漏检）。仅在 setOverlayDrawEnabled(true) 时发。
    void overlayDrawn(const QPointF& topLeft, const QPointF& bottomRight);

    /// 叠加框被拖动（topLeft / bottomRight 为新位置，图像坐标）。
    void overlayMoved(int index, const QPointF& topLeft, const QPointF& bottomRight);

    /// 叠加框被**缩放**（拖把手改了大小）。
    ///
    /// ⚠️ 与 overlayMoved 分开而不是合并成一个「矩形变了」的信号：
    ///    审计记录要能区分「复核员把框挪了一下」和「复核员改了框的大小」——
    ///    前者是校正 AI 的定位，后者往往意味着 AI 漏掉了一部分缺陷。
    ///    合并成一个信号后，变更历史里两种动作长得一模一样。
    void overlayResized(int index, const QPointF& topLeft, const QPointF& bottomRight);

    /// 标定线拉完：参数是线的**像素长度**（欧氏距离）。
    ///
    /// ⚠️ 只报像素数，不报 mm —— 画布不知道这条线代表多少毫米，
    ///    那要由用户输入（「这条线是 100mm」），换算在更上层做。
    void spacingCalibrationLineDrawn(double pixelLength);

    /// 标定被取消（Esc，或画布失去影像）。
    void spacingCalibrationCancelled();

    /// 完成一条测距线。参数是**像素长度**；mm 由上层按当前间距换算
    /// （画布内部画标签时已经自己算过一次）。
    void measurementAdded(double pixelLength);

    /// 几何变换（旋转 / 镜像）改变了叠加框坐标。
    ///
    /// 由 ImageCanvas 内部在变换完成后发出 —— **数据层必须跟着搬**，
    /// 否则下次 setDefectOverlays() 会把旧坐标再映射一次，框就飞了。
    void overlaysTransformed(int quarterTurns, bool flipHorizontal, bool flipVertical);

    /// 选中框上按了 Delete / Backspace（请求软删）。
    void overlayDeleteRequested(int index);

    /// 选中框上按了 Ctrl+D（请求复制一条）。
    void overlayDuplicateRequested(int index);

    /// 请求撤销 / 重做（Ctrl+Z / Ctrl+Y / Ctrl+Shift+Z）—— 由页面接到
    /// 缺陷面板的撤销栈。放在画布里发信号，是因为画布拿着焦点、能稳定收到按键。
    void undoRequested();
    void redoRequested();

protected:
    void drawForeground(QPainter* painter, const QRectF& rect) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    void buildScene();
    /// 按当前 LUT 重算贴图（拖 W/L 时走这里，不重新解码 DICOM）。
    void refreshPixmap();
    void centerOnImage();
    /// 画布尺寸没变就别重算，避免 resize 风暴里反复建 4096² 贴图。
    void scheduleFitAfterResize();

    /// 旋转 / 镜像后重建贴图（像素被重排，场景尺寸随之变化）。
    void rebuildTransformedImage();

    /// 重建全部叠加框 item。setDefectOverlays / setSelectedOverlay 都走它。
    void rebuildOverlayItems();

    /// 按当前变换量重算叠加框的显示坐标。
    QVector<DefectOverlay> mappedOverlays() const;

    /// 橡皮筋预览用的临时框（拖拽画框时显示）。
    QRectF rubberBandRect() const;

    /// 该给哪个框画把手：悬停优先，其次是选中；-1 = 没有。
    ///
    /// ⚠️ 它**不含**「光标下那个框」的兜底 —— 画把手要靠悬停/选中状态，
    ///    否则鼠标扫过画布时一排框会同时冒把手。命中测试用下面那个。
    int handleTargetIndex() const;

    /// 命中测试用：悬停 → 选中 → **光标下那个框**，依次兜底。
    ///
    /// ⚠️ 分成两个函数是有原因的。早先只在 hitTestHandle() 里做了兜底，
    ///    而 handleToolPress() 用 handleTargetIndex() 判「有没有目标」——
    ///    于是「把鼠标直接移到角上按下」时：hitTestHandle 认出了把手，
    ///    但 target 是 -1，分支直接跳过，落成「移动整框」。
    ///    表现是「第一次抓角抓不住，非得先悬停一下」。
    int handleTargetAt(const QPointF& imagePos) const;

    /// 命中哪个缩放把手。容差按视口像素算（见公开 API 的说明）。
    ResizeHandle hitTestHandle(const QPointF& imagePos) const;

    /// 按当前编辑状态算出框的**预览**矩形（图像坐标）。
    /// 拖动 / 缩放 / 画新框都走它，保证屏幕上看到的就是松手后会落库的。
    QRectF editedRect() const;

    /// 把某个把手拖到 `to` 后的新矩形。会做最小尺寸钳制。
    static QRectF resizedRect(const QRectF& origin, ResizeHandle handle, const QPointF& to);

    /// 在视口坐标系里画选中框的 8 个把手。
    void drawResizeHandles(QPainter* painter) const;

    /// 按当前工具解释一次鼠标按下。返回 true 表示已自行处理（不再走父类）。
    bool handleToolPress(const QPointF& imagePos, Qt::MouseButton button,
                         Qt::KeyboardModifiers modifiers);
    /// 按当前工具解释一次鼠标移动。
    void handleToolMove(const QPointF& imagePos);
    /// 按当前工具解释一次鼠标释放。
    void handleToolRelease(const QPointF& imagePos);

    /// 标定模式下的一次按下 / 移动 / 释放。返回 true 表示事件已被吃掉。
    bool handleCalibrationPress(const QPointF& imagePos);
    void handleCalibrationMove(const QPointF& imagePos);
    bool handleCalibrationRelease(const QPointF& imagePos);
    /// 画标定线与实时像素长度。
    void drawCalibrationOverlay(QPainter* painter);

    /// 落一条测距线（第二点已确定）。
    void finishMeasurement();
    /// 画已完成 / 进行中的测距线与长度标签。
    void drawMeasurements(QPainter* painter);

    QGraphicsScene* scene_ = nullptr;
    QGraphicsPixmapItem* imageItem_ = nullptr;

    /// 当前显示用的影像（可能被旋转/镜像重排过）。
    ImageData image_;

    /// 解码出来的原始影像（未旋转 / 未镜像）。几何变换以它为输入重算，
    /// 而不是反复在已变换结果上叠加 —— 叠加会累积重采样误差，
    /// 转 4 次 90° 就该回到原图，实际会糊掉一层。
    ImageData sourceImage_;

    WindowLevelLut lut_;
    PixelSpacing spacing_;

    QPixmap pixmap_;

    double zoom_ = 1.0;

    /// 滚轮每格的缩放百分比（见 setWheelZoomStepPercent）。
    int wheelZoomStepPercent_ = 15;

    bool crosshairVisible_ = true;
    QString emptyHint_;
    bool inverted_ = false;

    /// 累计旋转量（90° 的倍数，顺时针为正），范围 [0, 4)。
    int quarterTurns_ = 0;
    /// 累计镜像次数（奇数次 = 已镜像）。用计数而不是 bool，
    /// 这样「镜像两次」能精确回到原样，而不是被"取消"逻辑吞掉。
    int mirrorCountHorizontal_ = 0;
    int mirrorCountVertical_ = 0;

    /// 几何变换期间抑制 viewStateChanged，避免中途刷状态栏。
    bool transforming_ = false;

    /// 十字光标在视口坐标系里的位置；isNull 表示鼠标不在画布内。
    QPointF crosshairPos_;
    bool crosshairInside_ = false;

    bool fittingAfterResize_ = false;

    /// 「当前处于自动适配状态」——fitToView() 置真，用户/程序显式 setZoom() 置假。
    ///
    /// ⚠️ 窗口尺寸变化时**只**在自动适配状态下才重适配。之前用的是「当前
    ///    缩放与 fit 差 >5% 就重适配」，方向反了：放大后（差得远）反而被拽回
    ///    fit，而 fit 状态（差得近）却不重排 —— 表现为「只能缩小、不能放大」。
    bool autoFit_ = true;

    // -- 叠加框 ------------------------------------------------------------

    /// 数据层的叠加框（**未**按变换映射，存的是原始图像坐标）。
    QVector<DefectOverlay> overlays_;
    QVector<CanvasOverlayItem*> overlayItems_;
    int selectedOverlay_ = -1;
    bool overlayDrawEnabled_ = false;

    /// 叠加框整体不透明度（0..1）。见 setOverlayOpacity。
    double overlayOpacity_ = 1.0;

    ToolMode toolMode_ = ToolMode::kDraw;

    /// 鼠标交互状态。
    /// dragging: 正在平移画布 / 画框 / 移动叠加框。
    bool dragging_ = false;
    bool panning_ = false;             ///< 中键 / 空格 / 拖动画布工具
    /// 平移起点的视口坐标 + 起始滚动条值（拖拽平移用）。
    QPointF panStartViewPos_;
    int panStartH_ = 0;
    int panStartV_ = 0;
    bool drawingOverlay_ = false;      ///< 拖拽画新框
    bool movingOverlay_ = false;       ///< 拖拽移动已有框
    QPointF dragStartImage_;           ///< 拖拽起点（图像坐标）
    QPointF dragCurrentImage_;         ///< 当前点（图像坐标）
    int dragOverlayIndex_ = -1;        ///< 正在移动 / 缩放的框下标

    /// 正在拖的缩放把手；kNone 表示这次按下是「移动」而不是「缩放」。
    ResizeHandle activeHandle_ = ResizeHandle::kNone;
    /// 按下那一刻框的矩形。缩放全程以它为基准重算 ——
    /// 以「上一次的结果」为基准会累积漂移，拖十下之后框就飞了。
    QRectF dragOriginRect_;
    /// 鼠标悬停在哪个框上。它决定该给哪个框画把手、光标变成什么样。
    int hoveredOverlay_ = -1;

    // -- 像素间距标定 ------------------------------------------------------
    // 见 beginSpacingCalibration() 的注释：一次性模态，不是一个 ToolMode。
    bool calibratingSpacing_ = false;
    QPointF spacingStartImage_;   ///< 标定线起点（图像坐标）
    QPointF spacingEndImage_;     ///< 标定线终点（图像坐标）
    bool draggingSpacing_ = false;

    // -- 图上测距 ----------------------------------------------------------
    // ⚠️ Measurement 见公开段（ViewState 要用）。
    bool measureEnabled_ = false;
    bool measuring_ = false;  ///< 已点下第一点，等待第二点
    QPointF measureStartImage_;
    QPointF measureCurrentImage_;
    QVector<Measurement> measurements_;

    /// 注入的撤销栈（测距落线 / 清空进栈）。非拥有。
    QUndoStack* undoStack_ = nullptr;
};

}  // namespace weld::dr