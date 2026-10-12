#include "dr/ui/ImageCanvas.h"

#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QKeyEvent>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QScrollBar>
#include <QUndoCommand>
#include <QUndoStack>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

#include "dr/core/Geometry.h"
#include "dr/ui/Theme.h"

namespace weld::dr {
namespace {

/// 缩放钳位区间。10% 能看全 4096px 图到角落，800% 能数像素。
constexpr double kMinZoom = 0.10;
constexpr double kMaxZoom = 8.0;

/// 工具栏「放大 / 缩小」的步进。
/// 场景 Z 值。渲染顺序 = Z 值，见头文件说明。
constexpr int kZImage = 0;
constexpr int kZAnnotation = 20;
constexpr int kZCrosshair = 30;

/// 视图状态撤销命令（旋转 / 镜像 / 反相 / 窗宽窗位 / 缩放 / 测距）。
class ViewStateCommand : public QUndoCommand {
public:
    ViewStateCommand(ImageCanvas* canvas, ImageCanvas::ViewState before,
                     ImageCanvas::ViewState after, const QString& text)
        : canvas_(canvas), before_(std::move(before)), after_(std::move(after)) {
        setText(text);
    }
    void undo() override { canvas_->restoreViewState(before_); }
    void redo() override { canvas_->restoreViewState(after_); }

private:
    ImageCanvas* canvas_;
    ImageCanvas::ViewState before_;
    ImageCanvas::ViewState after_;
};

}  // namespace

ImageCanvas::ImageCanvas(QWidget* parent) : QGraphicsView(parent) {
    buildScene();

    // 滚轮缩放锚在鼠标位置 —— 评片时要盯着某个缺陷放大，不能让画面跳走。
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setResizeAnchor(QGraphicsView::AnchorViewCenter);
    setRenderHint(QPainter::SmoothPixmapTransform, true);
    setRenderHint(QPainter::Antialiasing, true);

    // 背景纯黑：胶片本底必须是黑的，否则读片时会把界面颜色误当成缺陷。
    setBackgroundBrush(QColor(Theme::Dark::kCanvas));

    // 拖动模式：QGraphicsView 自带滚动手势（ScrollHandDrag）与点选共存太乱，
    // 这里一律自己处理，Mode 保持 NoGesture。
    setDragMode(QGraphicsView::NoDrag);
    setMouseTracking(true);
    setOptimizationFlags(QGraphicsView::DontSavePainterState);

    // 没有影像时 scene rect 为空会让 viewport 无限缩小，给个最小可见区。
    scene_->setSceneRect(0, 0, 1, 1);
}

ImageCanvas::~ImageCanvas() = default;

void ImageCanvas::buildScene() {
    scene_ = new QGraphicsScene(this);
    setScene(scene_);

    imageItem_ = new QGraphicsPixmapItem();
    imageItem_->setZValue(kZImage);
    // 关闭 ItemCoordinateTransform / DeviceCoordinateTransform：
    // 我们只用 pixmap 的自然尺寸做缩放，不做任何逐像素变换。
    imageItem_->setTransformationMode(Qt::FastTransformation);
    imageItem_->setVisible(false);
    scene_->addItem(imageItem_);
}

// -- 影像 --------------------------------------------------------------------

void ImageCanvas::setImage(const ImageData& image) {
    // ⚠️ 判空与间距取自**入参 image**，不是成员 image_。
    //    早先写成 `sourceImage_ = image; spacing_ = image_.spacing();`
    //    —— 那一刻 image_ 还是上一张（甚至是空的），于是：
    //      * 空画布首次 setImage 时 image_.isNull() 为 true → 直接
    //        clearImage() 返回，**传入的影像被整个丢弃**；
    //      * 非空画布上会继承上一张的像素间距。
    sourceImage_ = image;
    spacing_ = image.spacing();

    if (sourceImage_.isNull()) {
        clearImage();
        return;
    }

    // 首帧定默认 W/L（2%~98% 分位）。之后 setWindowLevel() 只改 LUT，
    // 默认值保持不动 —— 「双击恢复默认」要能回到这一档。
    lut_.setDefaultFromImage(sourceImage_);
    lut_.rebuild(lut_.defaultWindowWidth(), lut_.defaultWindowLevel());
    inverted_ = false;

    // 新影像一律清掉几何变换：旋转/镜像是「针对当前这张图」的临时观察
    // 手段，不该跟着带到下一张 —— 否则打开一张新片发现它是转着的。
    quarterTurns_ = 0;
    mirrorCountHorizontal_ = 0;
    mirrorCountVertical_ = 0;

    // ⚠️ 叠加框也必须清掉。留着上一张的缺陷框，用户会以为 AI 在新图上
    //    检出了同样的缺陷 —— 而实际上那些框属于上一张图、属于另一个
    //    imageId。人工复核会立刻按新 imageId 重设叠加框，但画布不该依赖
    //    调用方记得清。
    overlays_.clear();
    selectedOverlay_ = -1;
    // 测距线属于上一张图，一起清掉。
    measurements_.clear();
    measuring_ = false;

    image_ = sourceImage_;
    refreshPixmap();
    fitToView();
    emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
}

void ImageCanvas::setEmptyHint(const QString& hint) {
    if (emptyHint_ == hint) return;
    emptyHint_ = hint;
    viewport()->update();
}

void ImageCanvas::clearImage() {
    // 换图必须退出标定 —— 标定线是钉在某一幅影像上的，换了图之后
    // 那条线的像素数属于上一张。
    cancelSpacingCalibration();
    image_ = ImageData();
    sourceImage_ = ImageData();
    pixmap_ = QPixmap();
    imageItem_->setPixmap(pixmap_);
    imageItem_->setVisible(false);
    scene_->setSceneRect(0, 0, 1, 1);
    // ⚠️ 叠加框必须一起清掉。换一张影像却留着上一张的缺陷框，
    //    用户会以为 AI 在新图上又检出了同样的缺陷 —— 而实际上那些框
    //    属于上一张图。
    overlays_.clear();
    hoveredOverlay_ = -1;
    dragOverlayIndex_ = -1;
    activeHandle_ = ResizeHandle::kNone;
    dragOriginRect_ = {};
    setSelectedOverlay(-1);
    selectedOverlay_ = -1;
    rebuildOverlayItems();
    // 测距线不属于任何影像，换图即清空。
    measurements_.clear();
    measuring_ = false;
    resetTransform();
    zoom_ = 1.0;
    quarterTurns_ = 0;
    mirrorCountHorizontal_ = 0;
    mirrorCountVertical_ = 0;
    crosshairInside_ = false;
    viewport()->update();
    emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
}

// -- 几何变换 ----------------------------------------------------------------

void ImageCanvas::rotateQuarter(int quarters) {
    if (sourceImage_.isNull() || quarters == 0) return;

    quarterTurns_ = ((quarterTurns_ + quarters) % 4 + 4) % 4;
    rebuildTransformedImage();
    // ⚠️ 必须通知数据层搬坐标。叠加框存的是**原始图像坐标**，像素已经被
    //    重排过了 —— 数据层不知道这件事，下次 setDefectOverlays() 会把
    //    旧坐标再映射一次，框就飞到对角去了。
    emit overlaysTransformed(quarterTurns_, isMirroredHorizontally(), isMirroredVertically());
    // 测距线存的是当前视图坐标，旋转后会对不上像素 —— 直接清掉重建。
    measurements_.clear();
    measuring_ = false;
    // 旋转后宽高可能互换，之前的缩放倍率会变得不合适（转 90° 后
    // 「显示全图」的倍率完全不同）。重新适配。
    fitToView();
}

void ImageCanvas::mirrorHorizontal() {
    if (sourceImage_.isNull()) return;
    ++mirrorCountHorizontal_;
    rebuildTransformedImage();
    emit overlaysTransformed(quarterTurns_, isMirroredHorizontally(), isMirroredVertically());
    measurements_.clear();
    measuring_ = false;
    fitToView();
}

void ImageCanvas::mirrorVertical() {
    if (sourceImage_.isNull()) return;
    ++mirrorCountVertical_;
    rebuildTransformedImage();
    emit overlaysTransformed(quarterTurns_, isMirroredHorizontally(), isMirroredVertically());
    measurements_.clear();
    measuring_ = false;
    fitToView();
}

QSize ImageCanvas::transformedSize() const {
    return QSize(image_.width(), image_.height());
}

void ImageCanvas::rebuildTransformedImage() {
    // ⚠️ **从 sourceImage_ 重算，不在 image_ 上叠加。**
    //    叠加会累积重采样误差：转 4 次 90° 理论上回到原图，
    //    实际上每转一次糊一层，四次之后细节已经不可逆地丢了 ——
    //    而「转一圈回来」是评片时验证读片方向的常见操作。
    const bool wasFitting = !image_.isNull() && zoom_ > 0.0;

    transforming_ = true;  ///< 抑制中途的 viewStateChanged

    ImageData transformed = sourceImage_;
    const int turns = quarterTurns_;
    const bool flipH = (mirrorCountHorizontal_ % 2) != 0;
    const bool flipV = (mirrorCountVertical_ % 2) != 0;

    if (turns != 0 || flipH || flipV) {
        const int w = sourceImage_.width();
        const int h = sourceImage_.height();
        // 旋转后的目标尺寸（宽高可能互换）。
        const QSize target = Geometry::rotatedSize(w, h, turns);

        ImageData output = ImageData::create(target.width(), target.height());
        for (int y = 0; y < target.height(); ++y) {
            for (int x = 0; x < target.width(); ++x) {
                // 目标像素 → 源像素（**逆映射**，方向不能搞反）。
                //
                // Geometry::rotateQuarter(p, +1) 是**顺时针** 90°，
                // 由像素下标写成点对关系是：
                //     source(i, j) → target(h - 1 - j, i)
                // 求逆得「目标 → 源」：
                //     target(ti, tj) ← source(tj, h - 1 - ti)
                //
                // ⚠️ 这里**不能**直接拿 rotateQuarter 当逆映射用：
                //    正向函数里 width/height 每转一次就交换一次，
                //    拿「已交换的尺寸」去调正向函数得到的是顺时针而非逆时针。
                //    早先版本写成 rotateQuarter(target, turns, w, h)，
                //    尺寸恰好也交换（肉眼看不出来），但像素整个反了。
                const int ti = x;
                const int tj = y;
                int si = ti;
                int sj = tj;
                switch (((turns % 4) + 4) % 4) {
                    case 1:  ///< 顺时针 90°：target(ti,tj) ← source(tj, h-1-ti)
                        si = tj;
                        sj = h - 1 - ti;
                        break;
                    case 2:  ///< 180°：对角翻转
                        si = w - 1 - ti;
                        sj = h - 1 - tj;
                        break;
                    case 3:  ///< 逆时针 90°：target(ti,tj) ← source(w-1-tj, ti)
                        si = w - 1 - tj;
                        sj = ti;
                        break;
                    default:
                        break;
                }
                QPointF source(qBound(0, si, w - 1) + 0.5, qBound(0, sj, h - 1) + 0.5);
                if (flipH) source = Geometry::mirrorHorizontal(source, w);
                if (flipV) source = Geometry::mirrorVertical(source, h);

                output.setValueAt(x, y, sourceImage_.valueAt(int(source.x()), int(source.y())));
            }
        }
        // 间距与元数据继承（间距是采集属性，不随显示变换改变）。
        output.setSpacing(sourceImage_.spacing());
        output.setSourcePath(sourceImage_.sourcePath());
        output.setMeta(sourceImage_.meta());
        transformed = output;
    }

    image_ = transformed;
    refreshPixmap();
    // 叠加框 item 的坐标是**映射后**的，随像素一起重建。
    rebuildOverlayItems();

    transforming_ = false;
    Q_UNUSED(wasFitting)
    emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
}

void ImageCanvas::refreshPixmap() {
    if (image_.isNull()) return;

    // ⚠️ 这里只做「LUT 查表」——不重新解码 DICOM。4096² 查表约 15ms，
    //    拖 W/L 时每帧一次，仍满足 60fps（16.6ms）里的大部分预算。
    const QImage mapped = lut_.apply(image_);
    if (mapped.isNull()) return;

    pixmap_ = QPixmap::fromImage(mapped);
    imageItem_->setPixmap(pixmap_);
    imageItem_->setVisible(true);
    imageItem_->setPos(0, 0);
    scene_->setSceneRect(0, 0, image_.width(), image_.height());
    viewport()->update();
}

// -- 窗宽窗位 ----------------------------------------------------------------

void ImageCanvas::setWindowLevel(int windowWidth, int windowLevel) {
    const bool widthChanged = windowWidth != lut_.windowWidth();
    const bool levelChanged = windowLevel != lut_.windowLevel();
    if (!widthChanged && !levelChanged) return;

    lut_.rebuild(windowWidth, windowLevel);
    if (image_.isNull()) {
        // 还没载入影像也要更新读数（状态栏立刻能看到）。
        emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
        return;
    }
    refreshPixmap();
    emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
}

void ImageCanvas::setDefaultWindowLevel(int windowWidth, int windowLevel) {
    lut_.setDefault(windowWidth, windowLevel);
    lut_.rebuild(lut_.defaultWindowWidth(), lut_.defaultWindowLevel());
    if (!image_.isNull()) refreshPixmap();
    emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
}

void ImageCanvas::setInverted(bool inverted) {
    if (inverted_ == inverted) return;
    inverted_ = inverted;
    lut_.setInverted(inverted_);  ///< 只改 LUT，不动 image_
    if (!image_.isNull()) refreshPixmap();
    emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
}

// -- 视图变换 ----------------------------------------------------------------

double ImageCanvas::zoom() const { return transform().m11(); }

void ImageCanvas::setZoom(double zoom, const QPointF& anchorViewPos) {
    const double clamped = std::min(kMaxZoom, std::max(kMinZoom, zoom));
    if (std::abs(clamped - zoom_) < 1e-9 && transform().m11() != 0.0) return;

    // 显式缩放 —— 退出「自动适配」状态，窗口尺寸变化不再抢这个缩放。
    autoFit_ = false;

    if (image_.isNull()) {
        zoom_ = std::max(kMinZoom, std::min(kMaxZoom, zoom));
        resetTransform();
        emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
        return;
    }

    QPointF anchor = anchorViewPos;
    if (anchor.isNull()) {
        anchor = QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0);
    }

    // 锚点对应的**图像点**，缩放前后必须一致（盯着缺陷放大的前提）。
    // ⚠️ 用 viewportTransform() 而不是 mapToScene()：后者只收整数 QPoint，
    //    会把锚点截断到整像素，高 DPI 屏上误差被放大好几倍。
    const QPointF imageBefore = viewToImage(anchor);

    // ⚠️ 参数名不能叫 zoom：它会遮住成员函数 zoom()。
    const double current = this->zoom();
    const double factor = current > 0.0 ? clamped / current : 1.0;
    scale(factor, factor);
    zoom_ = clamped;

    // ⚠️ **用闭式解算滚动条目标值，而不是「量漂移再补偿」**。
    //
    //    transform 只有缩放 s、滚动条值 V 以场景坐标计，两者的关系是：
    //        viewX = imageX * s - V      ⟹   imageX = (viewX + V) / s
    //    代入要求 imageX == imageBefore，直接解出：
    //        V_target = imageBefore * s_new - anchorViewX
    //
    //    早先的写法是「缩放后量一次漂移，再 setValue(value + drift)」。
    //    那是错的：QGraphicsView 在 scale() 之后**自己**就会按新变换重算
    //    滚动条位置，所以 setValue 里加的 drift 是在一个已经被动过的基点
    //    上叠加 —— 实测漂移 112.5px 纹丝不动（等于完全没补偿）。
    //    闭式解与 Qt 的内部调整无关，永远收敛。
    const int targetH = int(std::lround(imageBefore.x() * clamped - anchor.x()));
    const int targetV = int(std::lround(imageBefore.y() * clamped - anchor.y()));
    horizontalScrollBar()->setValue(targetH);
    verticalScrollBar()->setValue(targetV);

    viewport()->update();
    emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
}

void ImageCanvas::zoomBy(double factor, const QPointF& anchorViewPos) {
    if (factor <= 0.0) return;
    setZoom(zoom() * factor, anchorViewPos);
}

void ImageCanvas::setWheelZoomStepPercent(int percent) {
    wheelZoomStepPercent_ = std::min(200, std::max(1, percent));
}

void ImageCanvas::fitToView() {
    if (image_.isNull()) return;

    const double viewportWidth = std::max(1, viewport()->width());
    const double viewportHeight = std::max(1, viewport()->height());
    const double raw = std::min(viewportWidth / image_.width(), viewportHeight / image_.height());

    // ⚠️ 必须钳位。小图（图标、缩略后的样例）在 1600px 宽的画布上适配会
    //    得到 zoom ≈ 25 —— 远超 8.0 的上限，而且用户此时什么也做不了：
    //    「显示全图」把图撑爆画布、滚轮放大也到不了那个倍率。
    //    钳到上限后是「大图居中」，与主流看片软件的行为一致。
    const double factor = std::min(kMaxZoom, std::max(kMinZoom, raw));

    // transform 只有缩放，所以直接重设，而不是在现有缩放上累乘 ——
    // 累乘会把「适配留白」逐渐放大，几次点「显示全图」后图像就缩成一小团。
    resetTransform();
    scale(factor, factor);
    zoom_ = factor;
    autoFit_ = true;  ///< 进入「自动适配」状态：窗口尺寸变化会重排
    centerOnImage();
    viewport()->update();
    emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
}

void ImageCanvas::fitToWidth() {
    if (image_.isNull()) return;

    const double viewportWidth = std::max(1, viewport()->width());
    const double factor =
        std::min(kMaxZoom, std::max(kMinZoom, viewportWidth / image_.width()));

    resetTransform();
    scale(factor, factor);
    zoom_ = factor;
    autoFit_ = true;  ///< 宽度适配同样属于「自动适配」
    centerOnImage();
    viewport()->update();
    emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
}

void ImageCanvas::zoomToActualSize() {
    setZoom(1.0);
    // ⚠️ 显式居中。setZoom() 默认锚在**视口中心**并保持该图像点不动，
    //    所以「从放大状态点 1:1」之后，影像中心仍停在视口外的原处 ——
    //    对小于视口的图（小样例、局部截图），用户会看到图跑到边角上。
    if (!image_.isNull()) centerOnImage();
}

void ImageCanvas::resetView() {
    // ⚠️ 顺序：先清几何变换（会触发一次 rebuild + fitToView），
    //    再清反相与 W/L。放在最后调 fitToView 会白做两次全图重排。
    if (quarterTurns_ != 0 || mirrorCountHorizontal_ != 0 || mirrorCountVertical_ != 0) {
        quarterTurns_ = 0;
        mirrorCountHorizontal_ = 0;
        mirrorCountVertical_ = 0;
        rebuildTransformedImage();
    }

    setInverted(false);
    lut_.reset();

    if (!image_.isNull()) {
        refreshPixmap();
        fitToView();
    } else {
        resetTransform();
        zoom_ = 1.0;
    }
    emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
}

void ImageCanvas::showWholeImage() {
    fitToView();
    lut_.reset();
    if (!image_.isNull()) refreshPixmap();
    emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
}

// -- 间距与显示 --------------------------------------------------------------

void ImageCanvas::setSpacing(const PixelSpacing& spacing) {
    spacing_ = spacing;
    viewport()->update();
}

// -- 图上测距（直尺）---------------------------------------------------------

void ImageCanvas::setMeasureEnabled(bool enabled) {
    if (measureEnabled_ == enabled) return;
    measureEnabled_ = enabled;
    // 关闭时取消进行中的那条；已完成的保留（用户可能想对照着看）。
    measuring_ = false;
    setCursor(enabled ? Qt::CrossCursor : Qt::ArrowCursor);
    viewport()->update();
}

void ImageCanvas::clearMeasurements() {
    if (measurements_.isEmpty() && !measuring_) return;
    const ViewState before = captureViewState();
    measurements_.clear();
    measuring_ = false;
    viewport()->update();
    if (undoStack_ != nullptr) {
        undoStack_->push(new ViewStateCommand(this, before, captureViewState(), QStringLiteral("清空测距")));
    }
}

void ImageCanvas::finishMeasurement() {
    measuring_ = false;
    const QPointF delta = measureCurrentImage_ - measureStartImage_;
    const double pixels = std::hypot(delta.x(), delta.y());
    // 太短丢弃：手一抖点一下不该落下一条零长度的线。
    if (pixels < 3.0) {
        viewport()->update();
        return;
    }
    const ViewState before = captureViewState();
    Measurement measurement;
    measurement.a = measureStartImage_;
    measurement.b = measureCurrentImage_;
    measurements_.append(measurement);
    viewport()->update();
    emit measurementAdded(pixels);
    if (undoStack_ != nullptr) {
        undoStack_->push(new ViewStateCommand(this, before, captureViewState(), QStringLiteral("测距")));
    }
}

bool ImageCanvas::ViewState::operator==(const ViewState& other) const {
    return quarterTurns == other.quarterTurns && mirrorH == other.mirrorH &&
           mirrorV == other.mirrorV && inverted == other.inverted &&
           windowWidth == other.windowWidth && windowLevel == other.windowLevel &&
           qFuzzyCompare(zoom, other.zoom) && measurements == other.measurements;
}

ImageCanvas::ViewState ImageCanvas::captureViewState() const {
    ViewState state;
    state.quarterTurns = quarterTurns_;
    state.mirrorH = mirrorCountHorizontal_;
    state.mirrorV = mirrorCountVertical_;
    state.inverted = inverted_;
    state.windowWidth = lut_.windowWidth();
    state.windowLevel = lut_.windowLevel();
    state.zoom = zoom_;
    state.measurements = measurements_;
    return state;
}

void ImageCanvas::restoreViewState(const ViewState& state) {
    if (sourceImage_.isNull()) return;

    const bool geometryChanged = quarterTurns_ != state.quarterTurns ||
                                 mirrorCountHorizontal_ != state.mirrorH ||
                                 mirrorCountVertical_ != state.mirrorV;
    quarterTurns_ = state.quarterTurns;
    mirrorCountHorizontal_ = state.mirrorH;
    mirrorCountVertical_ = state.mirrorV;

    const bool invertChanged = inverted_ != state.inverted;
    inverted_ = state.inverted;

    if (geometryChanged) {
        rebuildTransformedImage();
        // 数据层要跟着搬坐标（与 rotateQuarter / mirror* 一致）。
        emit overlaysTransformed(quarterTurns_, isMirroredHorizontally(), isMirroredVertically());
    }

    setWindowLevel(state.windowWidth, state.windowLevel);
    if (invertChanged) refreshPixmap();  ///< setWindowLevel 没变时不会重画

    measurements_ = state.measurements;
    if (state.zoom > 0.0 && std::abs(state.zoom - zoom_) > 1e-9) setZoom(state.zoom);

    viewport()->update();
}

void ImageCanvas::drawMeasurements(QPainter* painter) {
    if (measurements_.isEmpty() && !measuring_) return;

    painter->save();
    QFont font = painter->font();
    font.setPointSize(10);
    painter->setFont(font);
    const QFontMetrics metrics(font);

    const auto drawOne = [&](const QPointF& aImage, const QPointF& bImage, bool inProgress) {
        const QPointF a = mapFromScene(aImage);
        const QPointF b = mapFromScene(bImage);
        QPen pen(QColor(Theme::Canvas::kSelection), 1.5,
                 inProgress ? Qt::DashLine : Qt::SolidLine);
        pen.setCosmetic(true);  ///< 不随缩放变粗
        painter->setPen(pen);
        painter->drawLine(a, b);

        // 两端各一条短竖线，像尺寸标注的界线。
        const QPointF normal(-(b - a).y(), (b - a).x());
        const double normalLength = std::hypot(normal.x(), normal.y());
        if (normalLength > 1e-6) {
            const QPointF unit = normal / normalLength * 6.0;
            painter->drawLine(a - unit, a + unit);
            painter->drawLine(b - unit, b + unit);
        }

        // 长度：已标定 → mm；未标定 → px 并注明「未标定」。
        bool calibrated = false;
        const double mm = Geometry::lengthMm(aImage, bImage, spacing_, &calibrated);
        const QString text =
            calibrated
                ? QStringLiteral("%1 mm").arg(mm, 0, 'f', 2)
                : QStringLiteral("%1 px（未标定）")
                      .arg(std::hypot((bImage - aImage).x(), (bImage - aImage).y()), 0, 'f', 1);

        // ⚠️ adjusted() 的正负别写反：正值把边往内收（缩小），负值才往外扩。
        //    写成 (5,2,-5,-2) 会把背景框缩得比文字还窄，文字被裁一截
        //    （「1.41 mm」显示成残缺的「.41 m」）。这里要的是「文字 + 内边距」。
        const QRect box = metrics.boundingRect(text).adjusted(-6, -3, 6, 3);
        const QPointF mid((a.x() + b.x()) / 2.0, (a.y() + b.y()) / 2.0);
        const QPointF anchor(mid.x() + 8.0, mid.y() - 8.0 - box.height());
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(Theme::Canvas::kOverlayBg));
        painter->drawRect(QRectF(anchor, box.size()));
        painter->setPen(QColor(Theme::Canvas::kOverlayText));
        painter->drawText(QRectF(anchor, box.size()), Qt::AlignCenter, text);
    };

    for (const Measurement& measurement : measurements_) {
        drawOne(measurement.a, measurement.b, /*inProgress=*/false);
    }
    if (measuring_) drawOne(measureStartImage_, measureCurrentImage_, /*inProgress=*/true);
    painter->restore();
}

void ImageCanvas::setCrosshairVisible(bool visible) {
    if (crosshairVisible_ == visible) return;
    crosshairVisible_ = visible;
    viewport()->update();
}

// -- 缺陷叠加框 --------------------------------------------------------------

void ImageCanvas::setDefectOverlays(const QVector<DefectOverlay>& overlays) {
    overlays_ = overlays;
    // 下标越界就退回未选 —— 否则 setDefectOverlays(更少的框) 之后
    // selectedOverlay_ 会指向一个不存在的框，点「删除」会删错东西。
    if (selectedOverlay_ >= overlays_.size()) selectedOverlay_ = -1;
    // ⚠️ hoveredOverlay_ 同样要钳。它决定「给哪个框画把手、抓哪个框的
    //    把手」—— 悬停的框被删掉之后下标会指向**别的**框，
    //    用户一点就改到了不相干的那个，而界面上完全看不出来。
    if (hoveredOverlay_ >= overlays_.size()) hoveredOverlay_ = -1;
    rebuildOverlayItems();
}

QVector<DefectOverlay> ImageCanvas::defectOverlays() const { return mappedOverlays(); }

void ImageCanvas::setSelectedOverlay(int index) {
    const int clamped =
        (index >= 0 && index < static_cast<int>(overlays_.size())) ? index : -1;
    if (clamped == selectedOverlay_) return;
    selectedOverlay_ = clamped;
    // 只改 item 的 overlay 字段 —— 不重建整批 item（重建会让 scene 抖动，
    // 密集缺陷下每次点选都闪一下）。
    for (int i = 0; i < overlayItems_.size(); ++i) {
        DefectOverlay overlay = mappedOverlays().at(i);
        overlay.selected = (i == selectedOverlay_);
        overlayItems_.at(i)->setOverlay(overlay);
    }
    viewport()->update();
}

int ImageCanvas::hitTestOverlay(const QPointF& imagePos) const {
    // 反向遍历：Z 值大（后添加 / 后画）的框在上面，点它就该选它。
    const QVector<DefectOverlay> mapped = mappedOverlays();
    for (int index = static_cast<int>(mapped.size()) - 1; index >= 0; --index) {
        // 被过滤 / 隐藏的框不可命中。
        if (mapped.at(index).hidden) continue;
        const QRectF rect = mapped.at(index).rect();
        if (rect.isEmpty()) continue;
        // 容差 3px：低倍率下细框几乎点不中。
        if (rect.adjusted(-3, -3, 3, 3).contains(imagePos)) return index;
    }
    return -1;
}

void ImageCanvas::setOverlayDrawEnabled(bool enabled) {
    if (overlayDrawEnabled_ == enabled) return;
    overlayDrawEnabled_ = enabled;
    setCursor(enabled ? Qt::CrossCursor : Qt::ArrowCursor);
    viewport()->update();
}

void ImageCanvas::setOverlayOpacity(double opacity) {
    const double clamped = std::min(1.0, std::max(0.1, opacity));
    if (std::abs(clamped - overlayOpacity_) < 1e-6) return;
    overlayOpacity_ = clamped;
    for (CanvasOverlayItem* item : overlayItems_) {
        if (item != nullptr) item->setOpacity(overlayOpacity_);
    }
    viewport()->update();
}

QVector<DefectOverlay> ImageCanvas::mappedOverlays() const {
    if (quarterTurns_ == 0 && mirrorCountHorizontal_ == 0 && mirrorCountVertical_ == 0) {
        return overlays_;
    }
    const bool flipH = isMirroredHorizontally();
    const bool flipV = isMirroredVertically();
    const int width = sourceImage_.isNull() ? image_.width() : sourceImage_.width();
    const int height = sourceImage_.isNull() ? image_.height() : sourceImage_.height();

    QVector<DefectOverlay> mapped;
    mapped.reserve(overlays_.size());
    for (const DefectOverlay& overlay : overlays_) {
        mapped.append(overlay.transformed(quarterTurns_, flipH, flipV, width, height));
    }
    return mapped;
}

void ImageCanvas::rebuildOverlayItems() {
    for (CanvasOverlayItem* item : overlayItems_) {
        if (item != nullptr) scene_->removeItem(item);
        delete item;  ///< 纯 Qt 对象，非 parent 化
    }
    overlayItems_.clear();

    const QVector<DefectOverlay> mapped = mappedOverlays();
    overlayItems_.reserve(mapped.size());
    for (int index = 0; index < mapped.size(); ++index) {
        DefectOverlay overlay = mapped.at(index);
        overlay.selected = (index == selectedOverlay_);
        auto* item = new CanvasOverlayItem(overlay);
        item->setIndex(index);
        item->setZValue(kZAnnotation);
        // 过滤 / 全局隐藏：不显示（命中测试也会跳过，见 hitTestOverlay）。
        item->setVisible(!overlay.hidden);
        item->setOpacity(overlayOpacity_);
        scene_->addItem(item);
        overlayItems_.append(item);
    }
    viewport()->update();
}

QRectF ImageCanvas::rubberBandRect() const {
    if (dragStartImage_.isNull() && dragCurrentImage_.isNull()) return {};
    return Geometry::normalized(dragStartImage_, dragCurrentImage_);
}

// -- 工具 --------------------------------------------------------------------

void ImageCanvas::setToolMode(ToolMode mode) {
    if (toolMode_ == mode) return;
    // ⚠️ 必须清掉进行中的拖拽。否则用户在「画框」工具下按了鼠标、
    //    切到「吸管」再松手 —— 松手事件会按**旧**工具的逻辑提交一个框。
    //    工具切换是唯一的中断点，不清就会漏出一个幽灵框。
    dragging_ = false;
    drawingOverlay_ = false;
    movingOverlay_ = false;
    toolMode_ = mode;

    // 光标跟着工具走。不改的话用户切到「擦除」还看到默认箭头，
    // 只能靠试一次才知道当前是什么工具。
    switch (mode) {
        case ToolMode::kPan: setCursor(Qt::OpenHandCursor); break;
        case ToolMode::kDraw: setCursor(Qt::CrossCursor); break;
        case ToolMode::kInspect: setCursor(Qt::ArrowCursor); break;
    }
    viewport()->update();
}

void ImageCanvas::resetWindowLevel() {
    // ⚠️ 只重置 W/L，**不动几何变换**。双击复位窗宽窗位是 Prompt §4.2
    //    的定义；若顺手把用户的旋转也撤掉，那是在替用户做决定。
    setWindowLevel(lut_.defaultWindowWidth(), lut_.defaultWindowLevel());
}

QString ImageCanvas::toolModeName() const {
    switch (toolMode_) {
        case ToolMode::kInspect: return QStringLiteral("选择");
        case ToolMode::kDraw: return QStringLiteral("框选区域");
        case ToolMode::kPan: return QStringLiteral("拖动画布");
    }
    return {};
}

bool ImageCanvas::handleToolPress(const QPointF& imagePos, Qt::MouseButton button,
                                  Qt::KeyboardModifiers modifiers) {
    if (image_.isNull()) return false;

    // 中键 / 空格：任何工具下都能临时平移。
    const bool wantsPan = button == Qt::MiddleButton ||
                          (button == Qt::LeftButton &&
                           modifiers.testFlag(Qt::ShiftModifier));
    if (wantsPan) {
        panning_ = true;
        return false;
    }
    if (button != Qt::LeftButton) return false;

    switch (toolMode_) {
        case ToolMode::kPan:
            panning_ = true;
            return true;

        case ToolMode::kDraw: {
            // ⚠️ 先判把手、再判整框。顺序反了的话，贴着角拖会变成
            //    「移动整个框」而不是「改大小」—— 而角上正是用户
            //    想改大小的地方。
            const ResizeHandle handle = hitTestHandle(imagePos);
            const int target = handleTargetAt(imagePos);
            if (handle != ResizeHandle::kNone && target >= 0) {
                const QVector<DefectOverlay> mapped = mappedOverlays();
                dragOriginRect_ = mapped.at(target).rect();
                activeHandle_ = handle;
                movingOverlay_ = true;
                dragOverlayIndex_ = target;
                setSelectedOverlay(target);
                return true;
            }

            const int hit = hitTestOverlay(imagePos);
            if (hit >= 0) {
                setSelectedOverlay(hit);
                emit overlayClicked(imagePos, hit);
                movingOverlay_ = true;
                activeHandle_ = ResizeHandle::kNone;  ///< 这次是「移动」
                dragOverlayIndex_ = hit;
                dragOriginRect_ = mappedOverlays().at(hit).rect();
                return true;
            }
            // 点空白处取消选中，然后开始画新框。
            if (selectedOverlay_ >= 0) setSelectedOverlay(-1);
            drawingOverlay_ = true;
            return true;
        }

        case ToolMode::kInspect: {
            // 「选择」态：可选中 / 移动 / 缩放**已有**框，但**不画新框**。
            // ⚠️ 与 kDraw 一样先判把手、再判整框（贴着角拖才是改大小）。
            const ResizeHandle handle = hitTestHandle(imagePos);
            const int target = handleTargetAt(imagePos);
            if (handle != ResizeHandle::kNone && target >= 0) {
                const QVector<DefectOverlay> mapped = mappedOverlays();
                dragOriginRect_ = mapped.at(target).rect();
                activeHandle_ = handle;
                movingOverlay_ = true;
                dragOverlayIndex_ = target;
                setSelectedOverlay(target);
                return true;
            }
            const int hit = hitTestOverlay(imagePos);
            if (hit >= 0) {
                setSelectedOverlay(hit);
                emit overlayClicked(imagePos, hit);
                movingOverlay_ = true;
                activeHandle_ = ResizeHandle::kNone;  ///< 这次是「移动」
                dragOverlayIndex_ = hit;
                dragOriginRect_ = mappedOverlays().at(hit).rect();
                return true;
            }
            // 点空白：只取消选中，不画框。
            setSelectedOverlay(-1);
            emit overlayClicked(imagePos, -1);
            return true;
        }
    }
    return false;
}

void ImageCanvas::handleToolMove(const QPointF& imagePos) {
    Q_UNUSED(imagePos)
    if (drawingOverlay_ || movingOverlay_) viewport()->update();
}

void ImageCanvas::handleToolRelease(const QPointF& imagePos) {
    if (drawingOverlay_) {
        drawingOverlay_ = false;
        const QRectF rect = rubberBandRect();
        viewport()->update();
        // ⚠️ 零面积框一律丢弃。原地点击会落一个 0×0 的缺陷 ——
        //    缺陷统计多了一条，界面上却看不出任何框。
        if (!rect.isEmpty() && rect.width() >= 2.0 && rect.height() >= 2.0) {
            emit overlayDrawn(rect.topLeft(), rect.bottomRight());
        }
        return;
    }

    if (movingOverlay_) {
        // ⚠️ 顺序要紧：editedRect() 内部就是按 movingOverlay_ / activeHandle_
        //    分支算的。先把标志清掉再问它要矩形，拿到的是空矩形 ——
        //    表现是「拖了半天，松手什么也没发生」，而不报任何错。
        const QRectF rect = editedRect();
        const int index = dragOverlayIndex_;
        const bool resizing = activeHandle_ != ResizeHandle::kNone;
        movingOverlay_ = false;
        dragOverlayIndex_ = -1;
        activeHandle_ = ResizeHandle::kNone;
        dragOriginRect_ = {};
        if (!rect.isEmpty() && index >= 0) {
            // 移动与缩放走**不同的信号** —— 审计记录要能区分
            // 「挪了一下框」和「改了框的大小」（见信号声明处）。
            if (resizing) {
                emit overlayResized(index, rect.topLeft(), rect.bottomRight());
            } else {
                emit overlayMoved(index, rect.topLeft(), rect.bottomRight());
            }
        }
        return;
    }

    Q_UNUSED(imagePos)
}

// -- 坐标换算 ----------------------------------------------------------------

QPointF ImageCanvas::viewToImage(const QPointF& viewPos) const {
    if (image_.isNull()) return {};
    // ⚠️ 必须用 **viewportTransform()**，不能用 transform()：
    //    transform() 只是缩放，**不含滚动偏移**；真正决定「视口像素 ↔
    //    图像坐标」的是 viewportTransform()（= transform + 平移）。
    //    早先误用 transform().inverted() 时，图一滚起来读数就全错 ——
    //    而「显示全图 → 滚动 → 吸管读数」正是评片最常见的动作序列。
    //
    // 也**不能**用 mapToScene()：它只接受整数 QPoint，把亚像素坐标截断。
    // 高 DPI 屏上鼠标坐标是物理像素，截断误差会放大到肉眼可见。
    return viewportTransform().inverted().map(viewPos);
}

QPointF ImageCanvas::imageToView(const QPointF& imagePos) const {
    if (image_.isNull()) return {};
    // 同上：viewportTransform 而不是 transform，且全程浮点（不用
    // mapFromScene，它会把结果截断成整数 QPoint）。
    return viewportTransform().map(imagePos);
}

int ImageCanvas::rawValueAtImage(const QPointF& imagePos) const {
    if (image_.isNull()) return -1;
    const int x = int(std::floor(imagePos.x()));
    const int y = int(std::floor(imagePos.y()));
    if (x < 0 || y < 0 || x >= image_.width() || y >= image_.height()) return -1;
    return int(image_.valueAt(x, y));
}

QPointF ImageCanvas::centerImagePos() const {
    if (image_.isNull()) return {};
    const QPointF center = mapToScene(viewport()->rect().center());
    return QPointF(center.x(), center.y());
}

void ImageCanvas::centerOnImage() {
    if (image_.isNull()) return;
    centerOn(QPointF(image_.width() / 2.0, image_.height() / 2.0));
}

// -- 绘制 --------------------------------------------------------------------

void ImageCanvas::drawForeground(QPainter* painter, const QRectF& rect) {
    Q_UNUSED(rect)
    if (painter == nullptr) return;

    // ⚠️ 必须重置变换：drawForeground 拿到的 painter 已经套了 view 的
    //    scale，若不重置，文字会跟着图像一起被放大到看不清。
    painter->resetTransform();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const QRectF viewportRect = QRectF(viewport()->rect());

    // -- 十字光标（Z=30，最上层）------------------------------------------
    // -- 十字光标 ---------------------------------------------------------
    // 1px 实线、#7F7F7F。只用一种样式：游标初级/中级/高级三个按钮已随
    // 工具栏裁剪移除，留着粗十字与读数气泡的分支就是永远走不到的代码。
    // ⚠️ 标定期间不画十字光标：标定线也是从光标处拉出来的，
    //    两套线叠在一起用户分不清哪条是要量的那条。
    if (crosshairVisible_ && crosshairInside_ && !image_.isNull() && !calibratingSpacing_) {
        painter->save();
        QPen pen(QColor(Theme::Canvas::kCrosshair), 1.0);
        pen.setCosmetic(true);  ///< 不随缩放变粗
        painter->setPen(pen);
        const double x = std::floor(crosshairPos_.x()) + 0.5;
        const double y = std::floor(crosshairPos_.y()) + 0.5;
        painter->drawLine(QPointF(x, 0.0), QPointF(x, viewportRect.height()));
        painter->drawLine(QPointF(0.0, y), QPointF(viewportRect.width(), y));
        painter->restore();
    }

    // -- 像素间距标定线 ---------------------------------------------------
    drawCalibrationOverlay(painter);

    // -- 图上测距线 -------------------------------------------------------
    drawMeasurements(painter);

    // -- 左上角信息叠加：W / L / S -----------------------------------------
    {
        const QString text =
            QStringLiteral("W:%1 L:%2 S:%3")
                .arg(lut_.windowWidth())
                .arg(lut_.windowLevel())
                .arg(zoom_, 0, 'f', 2);

        painter->save();
        QFont font = painter->font();
        font.setPointSize(10);
        painter->setFont(font);
        const QFontMetrics metrics(font);
        const QRect textRect = metrics.boundingRect(text).adjusted(-6, -3, 6, 3);

        // 背景框与文字用**同一个** size 基准（boundingRect 的 top 可能是负的，
        // 只取 width/height，两个矩形才严丝合缝）。
        const QRectF labelRect(0, 0, textRect.width(), textRect.height());
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(Theme::Canvas::kOverlayBg));
        painter->drawRect(labelRect);
        painter->setPen(QColor(Theme::Canvas::kOverlayText));
        painter->drawText(labelRect, Qt::AlignCenter, text);
        painter->restore();
    }

    // -- 橡皮筋预览（画新框 / 移动 / 缩放）--------------------------------
    // ⚠️ 三种编辑共用一个预览。屏幕上看到的必须就是松手后会落库的那个
    //    矩形 —— 各画各的话，移动的预览与实际写入会慢慢对不上。
    if (drawingOverlay_ || movingOverlay_) {
        painter->save();
        QPen pen(QColor(Theme::Canvas::kSelection), 1.0);
        pen.setCosmetic(true);
        // 虚线：实线的框会被误认为已落框。
        pen.setStyle(Qt::DashLine);
        painter->setPen(pen);
        const QRectF sceneRect = editedRect();
        if (!sceneRect.isEmpty()) {
            const QRectF viewRect = mapFromScene(sceneRect).boundingRect();
            painter->drawRect(viewRect);
        }
        painter->restore();
    }

    // -- 选中 / 悬停框的缩放把手 -------------------------------------------
    // 画在橡皮筋之后、空影像提示之前：把手要在所有框之上，
    // 否则会被后画的框盖住，看得见抓不着。
    if (toolMode_ == ToolMode::kDraw && !calibratingSpacing_) {
        drawResizeHandles(painter);
    }

    // -- 空影像提示 -------------------------------------------------------
    if (image_.isNull()) {
        painter->save();
        QFont font = painter->font();
        font.setPointSize(12);
        painter->setFont(font);
        painter->setPen(QColor(Theme::Canvas::kEmptyHint));
        // 兜底提示。**页面应当通过 setEmptyHint() 注入自己的话术** ——
        // 只有页面知道用户是从哪进来的、下一步该去哪。
        painter->drawText(viewportRect, Qt::AlignCenter,
                          emptyHint_.isEmpty() ? QStringLiteral("未载入影像") : emptyHint_);
        painter->restore();
    }
}

// -- 事件 --------------------------------------------------------------------

void ImageCanvas::mouseMoveEvent(QMouseEvent* event) {
    crosshairPos_ = event->position();
    crosshairInside_ = viewport()->rect().contains(event->position().toPoint());

    const QPointF imagePos = viewToImage(crosshairPos_);
    // 测距模式：实时预览第二点。
    if (measureEnabled_ && measuring_) {
        measureCurrentImage_ = imagePos;
        viewport()->update();
    }
    if (draggingSpacing_) {
        handleCalibrationMove(imagePos);
    } else if (dragging_ && panning_) {
        // 拖拽平移：按视口位移反向拖滚动条。
        const QPointF delta = event->position() - panStartViewPos_;
        horizontalScrollBar()->setValue(panStartH_ - int(delta.x()));
        verticalScrollBar()->setValue(panStartV_ - int(delta.y()));
    } else if (dragging_) {
        dragCurrentImage_ = imagePos;
        handleToolMove(imagePos);
    } else {
        // 没在拖拽时才算悬停 —— 拖动过程中光标要保持，否则手一抖光标
        // 就从「缩放」跳回「箭头」，用户会以为操作断了。
        const bool editMode = toolMode_ == ToolMode::kDraw || toolMode_ == ToolMode::kInspect;
        const int hovered = (editMode && !calibratingSpacing_ && !measureEnabled_)
                                ? hitTestOverlay(imagePos)
                                : -1;
        if (hovered != hoveredOverlay_) {
            hoveredOverlay_ = hovered;
            viewport()->update();  ///< 把手要跟着换框
        }
        if (editMode && !calibratingSpacing_ && !measureEnabled_) {
            setCursor(cursorForPosition(imagePos));
        }
    }

    // 测距模式一律十字光标。
    if (measureEnabled_) setCursor(Qt::CrossCursor);

    if (crosshairVisible_) viewport()->update();

    emit cursorImageMoved(imagePos, rawValueAtImage(imagePos));

    QGraphicsView::mouseMoveEvent(event);
}

void ImageCanvas::mousePressEvent(QMouseEvent* event) {
    crosshairPos_ = event->position();
    crosshairInside_ = viewport()->rect().contains(event->position().toPoint());
    if (crosshairVisible_) viewport()->update();

    const QPointF imagePos = viewToImage(crosshairPos_);
    dragging_ = true;
    dragStartImage_ = imagePos;
    dragCurrentImage_ = imagePos;

    // 测距模式优先于一切：左键点两点落线，右键清空。
    if (measureEnabled_ && !image_.isNull()) {
        if (event->button() == Qt::LeftButton) {
            if (!measuring_) {
                measuring_ = true;
                measureStartImage_ = imagePos;
                measureCurrentImage_ = imagePos;
            } else {
                measureCurrentImage_ = imagePos;
                finishMeasurement();
            }
            viewport()->update();
            event->accept();
            return;
        }
        if (event->button() == Qt::RightButton) {
            clearMeasurements();
            event->accept();
            return;
        }
    }

    // 标定优先：它是被按钮触发的一次性模态，期间画布上只有这一件事可做。
    if (handleCalibrationPress(imagePos)) {
        event->accept();
        return;
    }

    // 工具优先：命中就自己处理完，不再走默认的命中 / 选中逻辑。
    // 早先这里内联了一大段「框命中 → 选中 → 拖动 / 画新框」的分发，
    // 导致 ToolMode 形同虚设 —— 无论切到哪个工具，行为都一样。
    const bool handled = handleToolPress(imagePos, event->button(), event->modifiers());

    // 平移（拖动画布工具 / 中键 / Shift+左键）：记下起点，之后由 mouseMove
    // 拖滚动条。⚠️ 这条以前只把 panning_ 置位、**没人真的滚**，所以「拖动画布」
    // 按钮点了没反应。
    if (panning_) {
        panStartViewPos_ = event->position();
        panStartH_ = horizontalScrollBar()->value();
        panStartV_ = verticalScrollBar()->value();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    if (handled) {
        event->accept();
        return;
    }

    QGraphicsView::mousePressEvent(event);
}

void ImageCanvas::mouseReleaseEvent(QMouseEvent* event) {
    const QPointF imagePos = viewToImage(event->position());
    dragCurrentImage_ = imagePos;

    if (calibratingSpacing_ && handleCalibrationRelease(imagePos)) {
        event->accept();
        return;
    }

    if (toolMode_ != ToolMode::kInspect || dragging_ || drawingOverlay_ ||
        movingOverlay_) {
        handleToolRelease(imagePos);
        dragging_ = false;
        const bool wasPanning = panning_;
        panning_ = false;
        // 松开后把光标还原（拖拽期间是 ClosedHand）。
        if (wasPanning) {
            setCursor(toolMode_ == ToolMode::kPan ? Qt::OpenHandCursor : Qt::ArrowCursor);
        }
        event->accept();
        return;
    }

    dragging_ = false;
    panning_ = false;
    QGraphicsView::mouseReleaseEvent(event);
}

void ImageCanvas::mouseDoubleClickEvent(QMouseEvent* event) {
    if (!image_.isNull()) {
        const int hit = hitTestOverlay(viewToImage(event->position()));
        if (hit >= 0) {
            emit overlayDoubleClicked(hit);
            event->accept();
            return;
        }
    }
    // 没命中叠加框。双击复位窗宽窗位是「窗宽窗位」工具的定义，而该工具
    // 已随工具栏裁剪移除 —— 留一个永远没接收者的信号只会误导。
    QGraphicsView::mouseDoubleClickEvent(event);
}

void ImageCanvas::resizeEvent(QResizeEvent* event) {
    QGraphicsView::resizeEvent(event);
    // ⚠️ 窗口拖动时会连续触发 resizeEvent（每秒几十次）。此时若立刻
    //    「自适应宽度」重新算贴图尺寸，4096² 的图会被反复重建，
    //    拖窗口就卡成幻灯片。这里只在「原本就是适配模式」时重算，
    //    且只重算 transform，不重建贴图 —— 贴图与窗口尺寸无关。
    scheduleFitAfterResize();
}

void ImageCanvas::wheelEvent(QWheelEvent* event) {
    if (image_.isNull()) {
        QGraphicsView::wheelEvent(event);
        return;
    }

    // 优先用像素增量（触控板给的是连续小像素），否则用角度增量（鼠标每格 120）。
    QPoint delta = event->pixelDelta();
    if (delta.isNull()) delta = event->angleDelta();

    // ⌃/Ctrl（macOS 也认 ⌘）→ 缩放，以光标为锚点。
    if (event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)) {
        const int dy = delta.y() != 0 ? delta.y() : event->angleDelta().y();
        if (dy == 0) {
            event->accept();
            return;
        }
        // 每格（120）缩放 wheelZoomStepPercent_%；高分辨率滚轮是 120 的分数。
        const double base = 1.0 + wheelZoomStepPercent_ / 100.0;
        const double factor = std::pow(base, dy / 120.0);
        setZoom(zoom() * factor, event->position());
        event->accept();
        return;
    }

    // 其余：平移。Shift（或纯横向滚轮）→ 左右，否则上下。
    const bool horizontal =
        (event->modifiers() & Qt::ShiftModifier) || (delta.x() != 0 && delta.y() == 0);
    const int step = horizontal ? (delta.x() != 0 ? delta.x() : delta.y()) : delta.y();
    if (step != 0) {
        if (horizontal) {
            horizontalScrollBar()->setValue(horizontalScrollBar()->value() - step);
        } else {
            verticalScrollBar()->setValue(verticalScrollBar()->value() - step);
        }
    }
    event->accept();
}

void ImageCanvas::scheduleFitAfterResize() {
    if (fittingAfterResize_ || image_.isNull()) return;
    if (zoom_ <= 0.0) return;

    // ⚠️ **只**在「自动适配」状态下重适配：用户手动放大 / 缩小之后，窗口
    //    尺寸变化不该抢他的缩放。
    //    此前这里比的是「当前缩放与 fit 的差」，方向反了 —— 放大后（差得远）
    //    反而被拽回 fit，导致「只能缩小、不能放大」（放大时滚动条出现 →
    //    viewport 尺寸变化 → resizeEvent → 被拽回）。
    if (!autoFit_) return;

    fittingAfterResize_ = true;
    fitToView();
    fittingAfterResize_ = false;
}

// -- 像素间距标定 --------------------------------------------------------

void ImageCanvas::beginSpacingCalibration() {
    if (sourceImage_.isNull()) return;
    calibratingSpacing_ = true;
    draggingSpacing_ = false;
    spacingStartImage_ = {};
    spacingEndImage_ = {};
    setCursor(Qt::CrossCursor);
    // 标定期间关掉十字光标 —— 两条十字线叠在一起，用户分不清哪条是
    // 标定线。
    viewport()->update();
}

void ImageCanvas::cancelSpacingCalibration() {
    if (!calibratingSpacing_) return;
    calibratingSpacing_ = false;
    draggingSpacing_ = false;
    spacingStartImage_ = {};
    spacingEndImage_ = {};
    // 恢复成当前工具该有的光标。
    setToolMode(toolMode_);
    emit spacingCalibrationCancelled();
    viewport()->update();
}

bool ImageCanvas::handleCalibrationPress(const QPointF& imagePos) {
    if (!calibratingSpacing_) return false;
    draggingSpacing_ = true;
    spacingStartImage_ = imagePos;
    spacingEndImage_ = imagePos;
    return true;
}

void ImageCanvas::handleCalibrationMove(const QPointF& imagePos) {
    if (!draggingSpacing_) return;
    spacingEndImage_ = imagePos;
    viewport()->update();
}

bool ImageCanvas::handleCalibrationRelease(const QPointF& imagePos) {
    if (!draggingSpacing_) return calibratingSpacing_;
    draggingSpacing_ = false;
    spacingEndImage_ = imagePos;

    const QPointF delta = spacingEndImage_ - spacingStartImage_;
    const double pixels = std::hypot(delta.x(), delta.y());
    // ⚠️ 太短的线一律丢弃。两个像素之间的间距推不出每毫米多少像素 ——
    //    用户手一抖点一下，就会得到一个大得离谱的 mm/pixel，之后所有
    //    长度读数都错，而且界面上完全看不出来。
    if (pixels < 5.0) {
        spacingStartImage_ = {};
        spacingEndImage_ = {};
        emit spacingCalibrationCancelled();
        calibratingSpacing_ = false;
        setToolMode(toolMode_);
        viewport()->update();
        return true;
    }

    calibratingSpacing_ = false;
    setToolMode(toolMode_);
    emit spacingCalibrationLineDrawn(pixels);
    viewport()->update();
    return true;
}

void ImageCanvas::drawCalibrationOverlay(QPainter* painter) {
    if (!calibratingSpacing_ || sourceImage_.isNull()) return;

    // 起点已经按下但还在拖 → 画实时线；还没按下 → 只在光标处给个提示。
    painter->save();
    if (draggingSpacing_) {
        const QPointF a = mapFromScene(spacingStartImage_);
        const QPointF b = mapFromScene(spacingEndImage_);

        QPen pen(QColor(Theme::Canvas::kSelection), 1.5, Qt::DashLine);
        pen.setCosmetic(true);
        painter->setPen(pen);
        painter->drawLine(a, b);

        // 两端各画一个短竖线，像标注尺寸的界线。
        const QPointF normal = QPointF(-(b - a).y(), (b - a).x());
        const double length = std::hypot(normal.x(), normal.y());
        if (length > 1e-6) {
            const QPointF unit = normal / length * 6.0;
            painter->drawLine(a - unit, a + unit);
            painter->drawLine(b - unit, b + unit);
        }

        // 实时像素长度。这是用户唯一能核对的数字 —— 他要知道自己
        // 拉的是不是那条 100mm 的参考线。
        const double pixels = std::hypot((spacingEndImage_ - spacingStartImage_).x(),
                                         (spacingEndImage_ - spacingStartImage_).y());
        const QString text = QStringLiteral("%1 px").arg(pixels, 0, 'f', 1);
        QFont font = painter->font();
        font.setPointSize(10);
        painter->setFont(font);
        const QFontMetrics metrics(font);
        const QRect box = metrics.boundingRect(text).adjusted(-6, -3, 6, 3);
        const QPointF anchor((a.x() + b.x()) / 2.0 + 10.0, (a.y() + b.y()) / 2.0 - 10.0);
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(Theme::Canvas::kOverlayBg));
        painter->drawRect(QRectF(anchor, box.size()));
        painter->setPen(QColor(Theme::Canvas::kOverlayText));
        painter->drawText(QRectF(anchor, box.size()), Qt::AlignCenter, text);
    } else {
        // 还没起手：给一句操作提示，免得用户不知道现在该干什么。
        const QString text = QStringLiteral("沿已知尺寸拖一条参考线（Esc 取消）");
        QFont font = painter->font();
        font.setPointSize(10);
        painter->setFont(font);
        const QFontMetrics metrics(font);
        const QRect box = metrics.boundingRect(text).adjusted(-6, -3, 6, 3);
        const QPointF anchor(8.0, 8.0);
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(Theme::Canvas::kOverlayBg));
        painter->drawRect(QRectF(anchor, box.size()));
        painter->setPen(QColor(Theme::Canvas::kOverlayText));
        painter->drawText(QRectF(anchor, box.size()), Qt::AlignCenter, text);
    }
    painter->restore();
}

void ImageCanvas::keyPressEvent(QKeyEvent* event) {
    // Esc 退出标定。放在这里而不是页面上，是因为标定模式下画布拿走了
    // 焦点 —— 页面收不到这个按键。
    if (event->key() == Qt::Key_Escape && calibratingSpacing_) {
        cancelSpacingCalibration();
        event->accept();
        return;
    }
    // Esc 取消**进行中**的测距（第一条线未落定时）。已完成的线保留，
    // 用右键清空。
    if (event->key() == Qt::Key_Escape && measuring_) {
        measuring_ = false;
        viewport()->update();
        event->accept();
        return;
    }

    // 撤销 / 重做：画布拿着焦点，按键先到这里（比页面上的 QAction 稳）。
    if (event->modifiers() & Qt::ControlModifier) {
        const bool shift = event->modifiers() & Qt::ShiftModifier;
        if (event->key() == Qt::Key_Z && !shift) {
            emit undoRequested();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Y || (event->key() == Qt::Key_Z && shift)) {
            emit redoRequested();
            event->accept();
            return;
        }
    }

    // -- 选中框的键盘操作（labelme 式）-------------------------------------
    if (selectedOverlay_ >= 0 && isOverlayEditable(selectedOverlay_)) {
        if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
            emit overlayDeleteRequested(selectedOverlay_);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_D && (event->modifiers() & Qt::ControlModifier)) {
            emit overlayDuplicateRequested(selectedOverlay_);
            event->accept();
            return;
        }
        const double step = (event->modifiers() & Qt::ShiftModifier) ? 10.0 : 1.0;
        double dx = 0.0;
        double dy = 0.0;
        switch (event->key()) {
            case Qt::Key_Left: dx = -step; break;
            case Qt::Key_Right: dx = step; break;
            case Qt::Key_Up: dy = -step; break;
            case Qt::Key_Down: dy = step; break;
            default: break;
        }
        if (dx != 0.0 || dy != 0.0) {
            const QVector<DefectOverlay> mapped = mappedOverlays();
            if (selectedOverlay_ < mapped.size()) {
                const QRectF moved = mapped.at(selectedOverlay_).rect().translated(dx, dy);
                emit overlayMoved(selectedOverlay_, moved.topLeft(), moved.bottomRight());
                event->accept();
                return;
            }
        }
    }

    QGraphicsView::keyPressEvent(event);
}

void ImageCanvas::focusOutEvent(QFocusEvent* event) {
    // 画布失焦（用户去点属性面板）时**不**取消标定 —— 用户的动线就是
    // 「点按钮 → 到图上拉线」，中途点一下别处很常见。取消会让线白拉。
    QGraphicsView::focusOutEvent(event);
}
// -- 叠加框的拖动与缩放 -------------------------------------------------------

/// 把手的绘制半径（视口像素）。它是**屏幕尺寸**，不随缩放变 ——
/// 否则放大到 8× 时把手会小到看不见，缩到 0.1× 时会大到盖住整张图。
constexpr double kHandleRadius = 3.5;
/// 抓取容差（视口像素）。比绘制半径大一圈，让「差一点就点上」也能中。
constexpr double kHandleGrab = 7.0;
/// 框的最小边长（图像像素）。拖到这个尺寸就不让再小了。
constexpr double kMinOverlaySide = 2.0;

int ImageCanvas::handleTargetIndex() const {
    // 悬停的框优先：这样「鼠标移上去直接拖把手」就能用，
    // 不必先点一下选中。
    if (hoveredOverlay_ >= 0 && isOverlayEditable(hoveredOverlay_)) return hoveredOverlay_;
    if (selectedOverlay_ >= 0 && isOverlayEditable(selectedOverlay_)) return selectedOverlay_;
    return -1;
}

int ImageCanvas::handleTargetAt(const QPointF& imagePos) const {
    const int stateful = handleTargetIndex();
    if (stateful >= 0) return stateful;
    // 还没有悬停 / 选中状态时，就认光标下的那个框 ——
    // 「鼠标直接移到角上按下」是最自然的动作，不该要求先点一下。
    const int under = hitTestOverlay(imagePos);
    return (under >= 0 && isOverlayEditable(under)) ? under : -1;
}

bool ImageCanvas::isOverlayEditable(int index) const {
    if (index < 0) return false;
    const QVector<DefectOverlay> mapped = mappedOverlays();
    if (index >= mapped.size()) return false;
    // ⚠️ 已软删的缺陷不给把手。拖动或缩放一条「已删除」的记录没有意义，
    //    而且写回时会被 DefectPanel 拒绝，表现为「拖了但没反应」。
    //    被过滤 / 隐藏的框同样不给 —— 它在屏幕上看不见。
    if (mapped.at(index).hidden) return false;
    return !mapped.at(index).deleted;
}

QRectF ImageCanvas::overlayViewRect(int index) const {
    const QVector<DefectOverlay> mapped = mappedOverlays();
    if (index < 0 || index >= mapped.size()) return {};
    const QRectF rect = mapped.at(index).rect();
    if (rect.isEmpty()) return {};
    return mapFromScene(rect).boundingRect();
}

ImageCanvas::ResizeHandle ImageCanvas::hitTestHandle(const QPointF& imagePos) const {
    const int index = handleTargetAt(imagePos);
    if (index < 0) return ResizeHandle::kNone;

    const QRectF viewRect = overlayViewRect(index);
    if (viewRect.isEmpty()) return ResizeHandle::kNone;

    // 全程在**视口像素**里判距离 —— 见公开 API 的说明。
    const QPointF viewPos = mapFromScene(imagePos);
    const double left = viewRect.left();
    const double right = viewRect.right();
    const double top = viewRect.top();
    const double bottom = viewRect.bottom();
    const double midX = viewRect.center().x();
    const double midY = viewRect.center().y();

    const QPointF corners[] = {
        {left, top},  {midX, top},  {right, top},   {right, midY},
        {right, bottom}, {midX, bottom}, {left, bottom}, {left, midY},
    };
    const ResizeHandle handles[] = {
        ResizeHandle::kTopLeft,     ResizeHandle::kTop,    ResizeHandle::kTopRight,
        ResizeHandle::kRight,       ResizeHandle::kBottomRight,
        ResizeHandle::kBottom,      ResizeHandle::kBottomLeft, ResizeHandle::kLeft,
    };

    ResizeHandle best = ResizeHandle::kNone;
    double bestDistance = kHandleGrab;
    for (int i = 0; i < 8; ++i) {
        const double dx = viewPos.x() - corners[i].x();
        const double dy = viewPos.y() - corners[i].y();
        const double distance = std::hypot(dx, dy);
        if (distance <= bestDistance) {
            bestDistance = distance;
            best = handles[i];
        }
    }
    return best;
}

QRectF ImageCanvas::resizedRect(const QRectF& origin, ResizeHandle handle, const QPointF& to) {
    QRectF rect = origin.normalized();

    // ⚠️ 逐边**钳制**而不是「算出负宽高再 normalized()」：后者会让框
    //    在手越过对边时突然翻个面，用户看到的是框「跳」到另一侧。
    switch (handle) {
        case ResizeHandle::kTopLeft:
            rect.setLeft(std::min(to.x(), rect.right() - kMinOverlaySide));
            rect.setTop(std::min(to.y(), rect.bottom() - kMinOverlaySide));
            break;
        case ResizeHandle::kTop:
            rect.setTop(std::min(to.y(), rect.bottom() - kMinOverlaySide));
            break;
        case ResizeHandle::kTopRight:
            rect.setRight(std::max(to.x(), rect.left() + kMinOverlaySide));
            rect.setTop(std::min(to.y(), rect.bottom() - kMinOverlaySide));
            break;
        case ResizeHandle::kRight:
            rect.setRight(std::max(to.x(), rect.left() + kMinOverlaySide));
            break;
        case ResizeHandle::kBottomRight:
            rect.setRight(std::max(to.x(), rect.left() + kMinOverlaySide));
            rect.setBottom(std::max(to.y(), rect.top() + kMinOverlaySide));
            break;
        case ResizeHandle::kBottom:
            rect.setBottom(std::max(to.y(), rect.top() + kMinOverlaySide));
            break;
        case ResizeHandle::kBottomLeft:
            rect.setLeft(std::min(to.x(), rect.right() - kMinOverlaySide));
            rect.setBottom(std::max(to.y(), rect.top() + kMinOverlaySide));
            break;
        case ResizeHandle::kLeft:
            rect.setLeft(std::min(to.x(), rect.right() - kMinOverlaySide));
            break;
        case ResizeHandle::kNone:
            return origin;
    }
    return rect;
}

QRectF ImageCanvas::editedRect() const {
    if (drawingOverlay_) return rubberBandRect();

    // ⚠️ 先判**把手**，再判「整框平移」。缩放的整个过程中
    //    movingOverlay_ 也是 true（它就是「正在拖一个框」的意思），
    //    顺序反了的话缩放会被当成平移 —— 用户拖角拖了半天，
    //    框整体挪走了，大小一点没变。
    if (activeHandle_ != ResizeHandle::kNone) {
        return resizedRect(dragOriginRect_, activeHandle_, dragCurrentImage_);
    }

    if (movingOverlay_) {
        // 整框平移：用「按下时的矩形 + 位移」，而不是从 dragStart 重画 ——
        // 从 dragStart 重画的话，按下位置与框的相对偏移会被丢掉，
        // 用户会发现框「跳」到了鼠标下。
        const QPointF delta = dragCurrentImage_ - dragStartImage_;
        return dragOriginRect_.translated(delta);
    }
    return {};
}

Qt::CursorShape ImageCanvas::cursorForPosition(const QPointF& imagePos) const {
    const ResizeHandle handle = hitTestHandle(imagePos);
    switch (handle) {
        case ResizeHandle::kTopLeft:
        case ResizeHandle::kBottomRight:
            return Qt::SizeFDiagCursor;
        case ResizeHandle::kTopRight:
        case ResizeHandle::kBottomLeft:
            return Qt::SizeBDiagCursor;
        case ResizeHandle::kTop:
        case ResizeHandle::kBottom:
            return Qt::SizeVerCursor;
        case ResizeHandle::kLeft:
        case ResizeHandle::kRight:
            return Qt::SizeHorCursor;
        case ResizeHandle::kNone:
            break;
    }
    // 悬停在框上 → 四向移动光标，告诉用户「这里可以拖」。
    // ⚠️ 已软删的框不算 —— 它不可编辑，给「可拖」光标会让人白试一次。
    const int under = hitTestOverlay(imagePos);
    if (under >= 0 && isOverlayEditable(under)) return Qt::SizeAllCursor;
    return Qt::ArrowCursor;
}

void ImageCanvas::drawResizeHandles(QPainter* painter) const {
    const int index = handleTargetIndex();
    if (index < 0) return;

    const QRectF viewRect = overlayViewRect(index);
    if (viewRect.isEmpty()) return;

    // ⚠️ 画的时候**重置变换**：drawForeground 拿到的 painter 已经套了
    //    视图的 scale，不重置的话把手的尺寸会跟着缩放一起变 ——
    //    高倍下小到看不见，低倍下大到盖住整张图。
    painter->save();
    painter->resetTransform();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(QPen(QColor(Theme::Canvas::kSelection), 1.0));
    painter->setBrush(Theme::panel());

    const double r = kHandleRadius;
    const double left = viewRect.left();
    const double right = viewRect.right();
    const double top = viewRect.top();
    const double bottom = viewRect.bottom();
    const double midX = viewRect.center().x();
    const double midY = viewRect.center().y();

    const QPointF centers[] = {
        {left, top},     {midX, top},    {right, top},    {right, midY},
        {right, bottom}, {midX, bottom}, {left, bottom},  {left, midY},
    };
    for (const QPointF& center : centers) {
        painter->drawRect(QRectF(center.x() - r, center.y() - r, r * 2.0, r * 2.0));
    }
    painter->restore();
}

}  // namespace weld::dr