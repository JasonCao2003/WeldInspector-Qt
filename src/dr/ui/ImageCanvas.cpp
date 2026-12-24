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

constexpr double kMinZoom = 0.10;
constexpr double kMaxZoom = 8.0;

constexpr int kZImage = 0;
constexpr int kZAnnotation = 20;
constexpr int kZCrosshair = 30;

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

}

ImageCanvas::ImageCanvas(QWidget* parent) : QGraphicsView(parent) {
    buildScene();

    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setResizeAnchor(QGraphicsView::AnchorViewCenter);
    setRenderHint(QPainter::SmoothPixmapTransform, true);
    setRenderHint(QPainter::Antialiasing, true);

    setBackgroundBrush(QColor(Theme::Dark::kCanvas));

    setDragMode(QGraphicsView::NoDrag);
    setMouseTracking(true);
    setOptimizationFlags(QGraphicsView::DontSavePainterState);

    scene_->setSceneRect(0, 0, 1, 1);
}

ImageCanvas::~ImageCanvas() = default;

void ImageCanvas::buildScene() {
    scene_ = new QGraphicsScene(this);
    setScene(scene_);

    imageItem_ = new QGraphicsPixmapItem();
    imageItem_->setZValue(kZImage);
    imageItem_->setTransformationMode(Qt::FastTransformation);
    imageItem_->setVisible(false);
    scene_->addItem(imageItem_);
}


void ImageCanvas::setImage(const ImageData& image) {
    sourceImage_ = image;
    spacing_ = image.spacing();

    if (sourceImage_.isNull()) {
        clearImage();
        return;
    }

    lut_.setDefaultFromImage(sourceImage_);
    lut_.rebuild(lut_.defaultWindowWidth(), lut_.defaultWindowLevel());
    inverted_ = false;

    quarterTurns_ = 0;
    mirrorCountHorizontal_ = 0;
    mirrorCountVertical_ = 0;

    overlays_.clear();
    selectedOverlay_ = -1;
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
    image_ = ImageData();
    sourceImage_ = ImageData();
    pixmap_ = QPixmap();
    imageItem_->setPixmap(pixmap_);
    imageItem_->setVisible(false);
    scene_->setSceneRect(0, 0, 1, 1);
    overlays_.clear();
    hoveredOverlay_ = -1;
    dragOverlayIndex_ = -1;
    activeHandle_ = ResizeHandle::kNone;
    dragOriginRect_ = {};
    setSelectedOverlay(-1);
    selectedOverlay_ = -1;
    rebuildOverlayItems();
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


void ImageCanvas::rotateQuarter(int quarters) {
    if (sourceImage_.isNull() || quarters == 0) return;

    quarterTurns_ = ((quarterTurns_ + quarters) % 4 + 4) % 4;
    rebuildTransformedImage();
    emit overlaysTransformed(quarterTurns_, isMirroredHorizontally(), isMirroredVertically());
    measurements_.clear();
    measuring_ = false;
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
    const bool wasFitting = !image_.isNull() && zoom_ > 0.0;

    transforming_ = true;

    ImageData transformed = sourceImage_;
    const int turns = quarterTurns_;
    const bool flipH = (mirrorCountHorizontal_ % 2) != 0;
    const bool flipV = (mirrorCountVertical_ % 2) != 0;

    if (turns != 0 || flipH || flipV) {
        const int w = sourceImage_.width();
        const int h = sourceImage_.height();
        const QSize target = Geometry::rotatedSize(w, h, turns);

        ImageData output = ImageData::create(target.width(), target.height());
        for (int y = 0; y < target.height(); ++y) {
            for (int x = 0; x < target.width(); ++x) {
                const int ti = x;
                const int tj = y;
                int si = ti;
                int sj = tj;
                switch (((turns % 4) + 4) % 4) {
                    case 1:
                        si = tj;
                        sj = h - 1 - ti;
                        break;
                    case 2:
                        si = w - 1 - ti;
                        sj = h - 1 - tj;
                        break;
                    case 3:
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
        output.setSpacing(sourceImage_.spacing());
        output.setSourcePath(sourceImage_.sourcePath());
        output.setMeta(sourceImage_.meta());
        transformed = output;
    }

    image_ = transformed;
    refreshPixmap();
    rebuildOverlayItems();

    transforming_ = false;
    Q_UNUSED(wasFitting)
    emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
}

void ImageCanvas::refreshPixmap() {
    if (image_.isNull()) return;

    const QImage mapped = lut_.apply(image_);
    if (mapped.isNull()) return;

    pixmap_ = QPixmap::fromImage(mapped);
    imageItem_->setPixmap(pixmap_);
    imageItem_->setVisible(true);
    imageItem_->setPos(0, 0);
    scene_->setSceneRect(0, 0, image_.width(), image_.height());
    viewport()->update();
}


void ImageCanvas::setWindowLevel(int windowWidth, int windowLevel) {
    const bool widthChanged = windowWidth != lut_.windowWidth();
    const bool levelChanged = windowLevel != lut_.windowLevel();
    if (!widthChanged && !levelChanged) return;

    lut_.rebuild(windowWidth, windowLevel);
    if (image_.isNull()) {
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
    lut_.setInverted(inverted_);
    if (!image_.isNull()) refreshPixmap();
    emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
}


double ImageCanvas::zoom() const { return transform().m11(); }

void ImageCanvas::setZoom(double zoom, const QPointF& anchorViewPos) {
    const double clamped = std::min(kMaxZoom, std::max(kMinZoom, zoom));
    if (std::abs(clamped - zoom_) < 1e-9 && transform().m11() != 0.0) return;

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

    const QPointF imageBefore = viewToImage(anchor);

    const double current = this->zoom();
    const double factor = current > 0.0 ? clamped / current : 1.0;
    scale(factor, factor);
    zoom_ = clamped;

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

    const double factor = std::min(kMaxZoom, std::max(kMinZoom, raw));

    resetTransform();
    scale(factor, factor);
    zoom_ = factor;
    autoFit_ = true;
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
    autoFit_ = true;
    centerOnImage();
    viewport()->update();
    emit viewStateChanged(zoom_, lut_.windowWidth(), lut_.windowLevel());
}

void ImageCanvas::zoomToActualSize() {
    setZoom(1.0);
    if (!image_.isNull()) centerOnImage();
}

void ImageCanvas::resetView() {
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


void ImageCanvas::setSpacing(const PixelSpacing& spacing) {
    spacing_ = spacing;
    viewport()->update();
}


void ImageCanvas::setMeasureEnabled(bool enabled) {
    if (measureEnabled_ == enabled) return;
    measureEnabled_ = enabled;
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
        emit overlaysTransformed(quarterTurns_, isMirroredHorizontally(), isMirroredVertically());
    }

    setWindowLevel(state.windowWidth, state.windowLevel);
    if (invertChanged) refreshPixmap();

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
        pen.setCosmetic(true);
        painter->setPen(pen);
        painter->drawLine(a, b);

        const QPointF normal(-(b - a).y(), (b - a).x());
        const double normalLength = std::hypot(normal.x(), normal.y());
        if (normalLength > 1e-6) {
            const QPointF unit = normal / normalLength * 6.0;
            painter->drawLine(a - unit, a + unit);
            painter->drawLine(b - unit, b + unit);
        }

        bool calibrated = false;
        const double mm = Geometry::lengthMm(aImage, bImage, spacing_, &calibrated);
        const QString text =
            calibrated
                ? QStringLiteral("%1 mm").arg(mm, 0, 'f', 2)
                : QStringLiteral("%1 px（未标定）")
                      .arg(std::hypot((bImage - aImage).x(), (bImage - aImage).y()), 0, 'f', 1);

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
        drawOne(measurement.a, measurement.b,  false);
    }
    if (measuring_) drawOne(measureStartImage_, measureCurrentImage_,  true);
    painter->restore();
}

void ImageCanvas::setCrosshairVisible(bool visible) {
    if (crosshairVisible_ == visible) return;
    crosshairVisible_ = visible;
    viewport()->update();
}


void ImageCanvas::setDefectOverlays(const QVector<DefectOverlay>& overlays) {
    overlays_ = overlays;
    if (selectedOverlay_ >= overlays_.size()) selectedOverlay_ = -1;
    if (hoveredOverlay_ >= overlays_.size()) hoveredOverlay_ = -1;
    rebuildOverlayItems();
}

QVector<DefectOverlay> ImageCanvas::defectOverlays() const { return mappedOverlays(); }

void ImageCanvas::setSelectedOverlay(int index) {
    const int clamped =
        (index >= 0 && index < static_cast<int>(overlays_.size())) ? index : -1;
    if (clamped == selectedOverlay_) return;
    selectedOverlay_ = clamped;
    for (int i = 0; i < overlayItems_.size(); ++i) {
        DefectOverlay overlay = mappedOverlays().at(i);
        overlay.selected = (i == selectedOverlay_);
        overlayItems_.at(i)->setOverlay(overlay);
    }
    viewport()->update();
}

int ImageCanvas::hitTestOverlay(const QPointF& imagePos) const {
    const QVector<DefectOverlay> mapped = mappedOverlays();
    for (int index = static_cast<int>(mapped.size()) - 1; index >= 0; --index) {
        if (mapped.at(index).hidden) continue;
        const QRectF rect = mapped.at(index).rect();
        if (rect.isEmpty()) continue;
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
        delete item;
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


void ImageCanvas::setToolMode(ToolMode mode) {
    if (toolMode_ == mode) return;
    dragging_ = false;
    drawingOverlay_ = false;
    movingOverlay_ = false;
    toolMode_ = mode;

    switch (mode) {
        case ToolMode::kPan: setCursor(Qt::OpenHandCursor); break;
        case ToolMode::kDraw: setCursor(Qt::CrossCursor); break;
        case ToolMode::kInspect: setCursor(Qt::ArrowCursor); break;
    }
    viewport()->update();
}

void ImageCanvas::resetWindowLevel() {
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
                activeHandle_ = ResizeHandle::kNone;
                dragOverlayIndex_ = hit;
                dragOriginRect_ = mappedOverlays().at(hit).rect();
                return true;
            }
            if (selectedOverlay_ >= 0) setSelectedOverlay(-1);
            drawingOverlay_ = true;
            return true;
        }

        case ToolMode::kInspect: {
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
                activeHandle_ = ResizeHandle::kNone;
                dragOverlayIndex_ = hit;
                dragOriginRect_ = mappedOverlays().at(hit).rect();
                return true;
            }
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
        if (!rect.isEmpty() && rect.width() >= 2.0 && rect.height() >= 2.0) {
            emit overlayDrawn(rect.topLeft(), rect.bottomRight());
        }
        return;
    }

    if (movingOverlay_) {
        const QRectF rect = editedRect();
        const int index = dragOverlayIndex_;
        const bool resizing = activeHandle_ != ResizeHandle::kNone;
        movingOverlay_ = false;
        dragOverlayIndex_ = -1;
        activeHandle_ = ResizeHandle::kNone;
        dragOriginRect_ = {};
        if (!rect.isEmpty() && index >= 0) {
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


QPointF ImageCanvas::viewToImage(const QPointF& viewPos) const {
    if (image_.isNull()) return {};
    return viewportTransform().inverted().map(viewPos);
}

QPointF ImageCanvas::imageToView(const QPointF& imagePos) const {
    if (image_.isNull()) return {};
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


void ImageCanvas::drawForeground(QPainter* painter, const QRectF& rect) {
    Q_UNUSED(rect)
    if (painter == nullptr) return;

    painter->resetTransform();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const QRectF viewportRect = QRectF(viewport()->rect());

    if (crosshairVisible_ && crosshairInside_ && !image_.isNull()) {
        painter->save();
        QPen pen(QColor(Theme::Canvas::kCrosshair), 1.0);
        pen.setCosmetic(true);
        painter->setPen(pen);
        const double x = std::floor(crosshairPos_.x()) + 0.5;
        const double y = std::floor(crosshairPos_.y()) + 0.5;
        painter->drawLine(QPointF(x, 0.0), QPointF(x, viewportRect.height()));
        painter->drawLine(QPointF(0.0, y), QPointF(viewportRect.width(), y));
        painter->restore();
    }

    drawMeasurements(painter);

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

        const QRectF labelRect(0, 0, textRect.width(), textRect.height());
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(Theme::Canvas::kOverlayBg));
        painter->drawRect(labelRect);
        painter->setPen(QColor(Theme::Canvas::kOverlayText));
        painter->drawText(labelRect, Qt::AlignCenter, text);
        painter->restore();
    }

    if (drawingOverlay_ || movingOverlay_) {
        painter->save();
        QPen pen(QColor(Theme::Canvas::kSelection), 1.0);
        pen.setCosmetic(true);
        pen.setStyle(Qt::DashLine);
        painter->setPen(pen);
        const QRectF sceneRect = editedRect();
        if (!sceneRect.isEmpty()) {
            const QRectF viewRect = mapFromScene(sceneRect).boundingRect();
            painter->drawRect(viewRect);
        }
        painter->restore();
    }

    if (toolMode_ == ToolMode::kDraw) {
        drawResizeHandles(painter);
    }

    if (image_.isNull()) {
        painter->save();
        QFont font = painter->font();
        font.setPointSize(12);
        painter->setFont(font);
        painter->setPen(QColor(Theme::Canvas::kEmptyHint));
        painter->drawText(viewportRect, Qt::AlignCenter,
                          emptyHint_.isEmpty() ? QStringLiteral("未载入影像") : emptyHint_);
        painter->restore();
    }
}


void ImageCanvas::mouseMoveEvent(QMouseEvent* event) {
    crosshairPos_ = event->position();
    crosshairInside_ = viewport()->rect().contains(event->position().toPoint());

    const QPointF imagePos = viewToImage(crosshairPos_);
    if (measureEnabled_ && measuring_) {
        measureCurrentImage_ = imagePos;
        viewport()->update();
    }
    if (dragging_ && panning_) {
        const QPointF delta = event->position() - panStartViewPos_;
        horizontalScrollBar()->setValue(panStartH_ - int(delta.x()));
        verticalScrollBar()->setValue(panStartV_ - int(delta.y()));
    } else if (dragging_) {
        dragCurrentImage_ = imagePos;
        handleToolMove(imagePos);
    } else {
        const bool editMode = toolMode_ == ToolMode::kDraw || toolMode_ == ToolMode::kInspect;
        const int hovered = (editMode && !measureEnabled_)
                                ? hitTestOverlay(imagePos)
                                : -1;
        if (hovered != hoveredOverlay_) {
            hoveredOverlay_ = hovered;
            viewport()->update();
        }
        if (editMode && !measureEnabled_) {
            setCursor(cursorForPosition(imagePos));
        }
    }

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

    const bool handled = handleToolPress(imagePos, event->button(), event->modifiers());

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

    if (toolMode_ != ToolMode::kInspect || dragging_ || drawingOverlay_ ||
        movingOverlay_) {
        handleToolRelease(imagePos);
        dragging_ = false;
        const bool wasPanning = panning_;
        panning_ = false;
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
    QGraphicsView::mouseDoubleClickEvent(event);
}

void ImageCanvas::resizeEvent(QResizeEvent* event) {
    QGraphicsView::resizeEvent(event);
    scheduleFitAfterResize();
}

void ImageCanvas::wheelEvent(QWheelEvent* event) {
    if (image_.isNull()) {
        QGraphicsView::wheelEvent(event);
        return;
    }

    QPoint delta = event->pixelDelta();
    if (delta.isNull()) delta = event->angleDelta();

    if (event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)) {
        const int dy = delta.y() != 0 ? delta.y() : event->angleDelta().y();
        if (dy == 0) {
            event->accept();
            return;
        }
        const double base = 1.0 + wheelZoomStepPercent_ / 100.0;
        const double factor = std::pow(base, dy / 120.0);
        setZoom(zoom() * factor, event->position());
        event->accept();
        return;
    }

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

    if (!autoFit_) return;

    fittingAfterResize_ = true;
    fitToView();
    fittingAfterResize_ = false;
}

void ImageCanvas::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape && measuring_) {
        measuring_ = false;
        viewport()->update();
        event->accept();
        return;
    }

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

    if (selectedOverlay_ >= 0 && isOverlayEditable(selectedOverlay_)) {
        if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
            emit overlayDeleteRequested(selectedOverlay_);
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


constexpr double kHandleRadius = 3.5;
constexpr double kHandleGrab = 7.0;
constexpr double kMinOverlaySide = 2.0;

int ImageCanvas::handleTargetIndex() const {
    if (hoveredOverlay_ >= 0 && isOverlayEditable(hoveredOverlay_)) return hoveredOverlay_;
    if (selectedOverlay_ >= 0 && isOverlayEditable(selectedOverlay_)) return selectedOverlay_;
    return -1;
}

int ImageCanvas::handleTargetAt(const QPointF& imagePos) const {
    const int stateful = handleTargetIndex();
    if (stateful >= 0) return stateful;
    const int under = hitTestOverlay(imagePos);
    return (under >= 0 && isOverlayEditable(under)) ? under : -1;
}

bool ImageCanvas::isOverlayEditable(int index) const {
    if (index < 0) return false;
    const QVector<DefectOverlay> mapped = mappedOverlays();
    if (index >= mapped.size()) return false;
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

    if (activeHandle_ != ResizeHandle::kNone) {
        return resizedRect(dragOriginRect_, activeHandle_, dragCurrentImage_);
    }

    if (movingOverlay_) {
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
    const int under = hitTestOverlay(imagePos);
    if (under >= 0 && isOverlayEditable(under)) return Qt::SizeAllCursor;
    return Qt::ArrowCursor;
}

void ImageCanvas::drawResizeHandles(QPainter* painter) const {
    const int index = handleTargetIndex();
    if (index < 0) return;

    const QRectF viewRect = overlayViewRect(index);
    if (viewRect.isEmpty()) return;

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

}