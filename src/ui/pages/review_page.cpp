#include "ui/pages/review_page.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QShowEvent>
#include <QSplitter>
#include <QTimer>
#include <QToolBar>
#include <QUndoCommand>
#include <QUndoStack>
#include <QVBoxLayout>

#include <algorithm>

#include "app/config.h"
#include "app/logging.h"
#include "app/ui_settings.h"
#include "core/review_document.h"
#include "core/rules.h"
#include "db/database.h"
#include "db/repository.h"
#include "dr/io/ImageExporter.h"
#include "dr/ui/ImageCanvas.h"
#include "dr/ui/PropertyPanel.h"
#include "dr/ui/TagViewerDialog.h"
#include "dr/ui/Theme.h"
#include "ui/export_options_dialog.h"
#include "ui/review/DefectEditDialog.h"
#include "ui/review/DefectFields.h"
#include "ui/review/DefectPanel.h"
#include "ui/main_window.h"
#include "ui/review/ReviewImageLoader.h"

namespace weld {
namespace {

constexpr const char* kLogger = "weldinspector.ui.review";

constexpr int kPropertyPanelWidth = 380;

class CanvasViewCommand : public QUndoCommand {
public:
    CanvasViewCommand(dr::ImageCanvas* canvas, dr::ImageCanvas::ViewState before,
                      dr::ImageCanvas::ViewState after, const QString& text)
        : canvas_(canvas), before_(std::move(before)), after_(std::move(after)) {
        setText(text);
    }
    void undo() override { canvas_->restoreViewState(before_); }
    void redo() override { canvas_->restoreViewState(after_); }

private:
    dr::ImageCanvas* canvas_;
    dr::ImageCanvas::ViewState before_;
    dr::ImageCanvas::ViewState after_;
};

}


ReviewPage::ReviewPage(MainWindow* owner, QWidget* parent)
    : QWidget(parent), mw_(owner) {
    if (owner != nullptr) {
        db_ = &owner->db();
        repo_ = &owner->repo();
    }
    loader_ = std::make_unique<ReviewImageLoader>(this);

    buildUi();
    connectToolBars();
    connectPanels();
    applyPersistedUiSettings();

    if (defectPanel_ != nullptr && defectPanel_->undoStack() != nullptr) {
        QUndoStack* stack = defectPanel_->undoStack();
        QAction* undoAction = stack->createUndoAction(this, QStringLiteral("撤销"));
        undoAction->setShortcut(QKeySequence::Undo);
        undoAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        addAction(undoAction);

        QAction* redoAction = stack->createRedoAction(this, QStringLiteral("重做"));
        redoAction->setShortcuts({QKeySequence::Redo, QKeySequence(QStringLiteral("Ctrl+Y"))});
        redoAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        addAction(redoAction);
    }
}

ReviewPage::~ReviewPage() {
    if (loader_) loader_->waitForFinished();
}


void ReviewPage::buildUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    for (QToolBar* bar : buildToolBars()) root->addWidget(bar);

    canvas_ = new dr::ImageCanvas(this);

    propertyPanel_ = new dr::PropertyPanel(this);
    propertyPanel_->setFixedWidth(kPropertyPanelWidth);

    defectPanel_ = new DefectPanel(this);
    propertyPanel_->insertExternalTab(0, QStringLiteral("缺陷复核"), defectPanel_);
    propertyPanel_->setCurrentTab(0);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(canvas_);
    splitter->addWidget(propertyPanel_);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 0);
    splitter->setChildrenCollapsible(false);
    root->addWidget(splitter, 1);

    canvas_->setEmptyHint(QStringLiteral("未载入影像\n请从「智能评片」的检测结果，"
                             "或「历史任务」的记录中打开一张影像"));
    canvas_->clearImage();
}

QList<QToolBar*> ReviewPage::buildToolBars() {
    const QList<QToolBar*> bars = dr::ToolBarBuilder::build(this, this, &actions_);
    if (!bars.isEmpty()) bar_ = bars.at(0);

    for (QToolBar* bar : bars) {
        bar->setVisible(true);
        bar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    }
    return bars;
}

void ReviewPage::connectToolBars() {
    const dr::ToolBarBuilder::ViewActions& view = actions_.view;
    const dr::ToolBarBuilder::ToolActions& tool = actions_.tool;

    const auto bind = [this](QAction* action, auto method) {
        if (action != nullptr) connect(action, &QAction::triggered, this, method);
    };

    bind(view.fitInView, &ReviewPage::onFitInView);
    bind(view.reset, &ReviewPage::onResetView);
    bind(view.increaseContrast, &ReviewPage::onIncreaseContrast);
    bind(view.decreaseContrast, &ReviewPage::onDecreaseContrast);
    bind(view.invert, &ReviewPage::onInvert);
    bind(view.mirrorHorizontal, &ReviewPage::onMirrorHorizontal);
    bind(view.rotateCcw, &ReviewPage::onRotateCcw);
    bind(view.rotateCw, &ReviewPage::onRotateCw);
    bind(view.dicomTagInfo, &ReviewPage::onShowTags);
    bind(view.saveAs, &ReviewPage::onExportAs);

    if (tool.ruler != nullptr) {
        connect(tool.ruler, &QAction::toggled, this, &ReviewPage::onRulerToggled);
    }
    if (actions_.toolGroup != nullptr) {
        connect(actions_.toolGroup, &QActionGroup::triggered, this, &ReviewPage::onToolTriggered);
    }

    if (tool.pan != nullptr) {
        tool.pan->setChecked(true);
        if (canvas_ != nullptr) {
            canvas_->setOverlayDrawEnabled(false);
            canvas_->setToolMode(dr::ImageCanvas::ToolMode::kPan);
        }
    }
}

void ReviewPage::applyPersistedUiSettings() {
    if (canvas_ == nullptr) return;
    canvas_->setCrosshairVisible(UiSettings::crosshairVisible());
    canvas_->setWheelZoomStepPercent(UiSettings::zoomStepPercent());
    if (actions_.tool.ruler != nullptr) {
        const QSignalBlocker blocker(actions_.tool.ruler);
        actions_.tool.ruler->setChecked(false);
    }
}

void ReviewPage::connectPanels() {

    if (canvas_ != nullptr && canvas_->viewport() != nullptr) {
        canvas_->viewport()->installEventFilter(this);
    }

    connect(canvas_, &dr::ImageCanvas::cursorImageMoved, this, &ReviewPage::onCursorMoved);
    connect(canvas_, &dr::ImageCanvas::overlayClicked, this,
            &ReviewPage::onCanvasOverlayClicked);
    connect(canvas_, &dr::ImageCanvas::overlayDrawn, this, &ReviewPage::onCanvasOverlayDrawn);
    connect(canvas_, &dr::ImageCanvas::overlayMoved, this, &ReviewPage::onCanvasOverlayMoved);
    connect(canvas_, &dr::ImageCanvas::overlayResized, this,
            &ReviewPage::onCanvasOverlayResized);
    connect(canvas_, &dr::ImageCanvas::overlayDoubleClicked, this,
            &ReviewPage::onCanvasOverlayDoubleClicked);
    connect(canvas_, &dr::ImageCanvas::measurementAdded, this, [this](double pixels) {
        emit statusMessage(QStringLiteral("已添加测距线（%1 px）").arg(pixels, 0, 'f', 1));
    });
    connect(canvas_, &dr::ImageCanvas::overlaysTransformed, this,
            &ReviewPage::onCanvasOverlaysTransformed);
    connect(canvas_, &dr::ImageCanvas::overlayDeleteRequested, this, [this](int index) {
        if (defectPanel_ != nullptr) defectPanel_->deleteDefectAt(index, QStringLiteral("键盘删除"));
    });
    connect(canvas_, &dr::ImageCanvas::undoRequested, this, [this] {
        if (defectPanel_ != nullptr && defectPanel_->undoStack() != nullptr)
            defectPanel_->undoStack()->undo();
    });
    connect(canvas_, &dr::ImageCanvas::redoRequested, this, [this] {
        if (defectPanel_ != nullptr && defectPanel_->undoStack() != nullptr)
            defectPanel_->undoStack()->redo();
    });

    connect(loader_.get(), &ReviewImageLoader::placeholderReady, this,
            &ReviewPage::onPlaceholderReady);
    connect(loader_.get(), &ReviewImageLoader::rawReady, this, &ReviewPage::onRawReady);
    connect(loader_.get(), &ReviewImageLoader::loadFailed, this, &ReviewPage::onLoadFailed);

    connect(defectPanel_, &DefectPanel::selectionChanged, this,
            [this](int index) { canvas_->setSelectedOverlay(index); });
    connect(defectPanel_, &DefectPanel::listRowClicked, this,
            [this](int) { clearActiveTool(); });
    connect(defectPanel_, &DefectPanel::defectsChanged, this, &ReviewPage::onDefectsChanged);
    connect(defectPanel_, &DefectPanel::gradeConfirmed, this, &ReviewPage::onGradeConfirmed);
    connect(defectPanel_, &DefectPanel::exportRequested, this, &ReviewPage::exportCurrent);
    connect(defectPanel_, &DefectPanel::statusMessage, this, &ReviewPage::statusMessage);
    connect(defectPanel_, &DefectPanel::overlayOpacityChanged, this, [this](int percent) {
        if (canvas_ != nullptr) canvas_->setOverlayOpacity(percent / 100.0);
    });


    if (defectPanel_ != nullptr) {
        defectPanel_->setDataLayer(db_, repo_);
        if (canvas_ != nullptr) canvas_->setUndoStack(defectPanel_->undoStack());
    }
}

void ReviewPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
}

bool ReviewPage::eventFilter(QObject* watched, QEvent* event) {
    if (canvas_ != nullptr && watched == canvas_->viewport()) {
        if (event->type() == QEvent::MouseButtonPress) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton) {
                canvasPressViewPos_ = mouse->position();
                canvasClickPending_ = true;
            } else if (mouse->button() == Qt::RightButton &&
                       !canvas_->isMeasureEnabled()) {
                canvasRightPressViewPos_ = mouse->position();
                canvasRightClickPending_ = true;
            }
        } else if (event->type() == QEvent::MouseButtonRelease) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton && canvasClickPending_) {
                canvasClickPending_ = false;
                const QPointF delta = mouse->position() - canvasPressViewPos_;
                const bool isClick = qAbs(delta.x()) <= 4.0 && qAbs(delta.y()) <= 4.0;
                if (isClick && !canvas_->isMeasureEnabled()) {
                    const int hit =
                        canvas_->hitTestOverlay(canvas_->viewToImage(mouse->position()));
                    if (hit >= 0) {
                        QTimer::singleShot(0, this, [this, hit] {
                            if (defectPanel_ == nullptr) return;
                            defectPanel_->setSelectedIndex(hit, true);
                            defectPanel_->openEditor(hit);
                        });
                    }
                }
            } else if (mouse->button() == Qt::RightButton && canvasRightClickPending_) {
                canvasRightClickPending_ = false;
                const QPointF delta = mouse->position() - canvasRightPressViewPos_;
                const bool isClick = qAbs(delta.x()) <= 4.0 && qAbs(delta.y()) <= 4.0;
                if (isClick) {
                    const int hit =
                        canvas_->hitTestOverlay(canvas_->viewToImage(mouse->position()));
                    const QPoint globalPos = mouse->globalPosition().toPoint();
                    QTimer::singleShot(0, this, [this, hit, globalPos] {
                        showOverlayContextMenu(hit, globalPos);
                    });
                }
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ReviewPage::showOverlayContextMenu(int index, const QPoint& globalPos) {
    if (defectPanel_ == nullptr) return;

    QMenu menu(this);
    if (index >= 0) {
        defectPanel_->setSelectedIndex(index, true);

        const QVector<QVariantMap>& defects = defectPanel_->defects();
        const bool valid = index < defects.size();
        const bool deleted = valid && defectDeleted(defects.at(index));

        QAction* edit = menu.addAction(QStringLiteral("编辑…"));
        QAction* remove = menu.addAction(QStringLiteral("删除"));
        remove->setEnabled(!deleted);
        QAction* restore = menu.addAction(QStringLiteral("恢复"));
        restore->setEnabled(deleted);
        menu.addSeparator();

        QAction* chosen = menu.exec(globalPos);
        if (chosen == edit) {
            defectPanel_->openEditor(index);
        } else if (chosen == remove) {
            defectPanel_->deleteDefectAt(index, QStringLiteral("右键删除"));
        } else if (chosen == restore) {
            defectPanel_->restoreDefectAt(index, QStringLiteral("右键恢复"));
        }
        return;
    }

    QAction* hide = menu.addAction(defectPanel_->overlaysHidden() ? QStringLiteral("显示叠加框")
                                                                  : QStringLiteral("隐藏叠加框"));
    QAction* fitWidth = menu.addAction(QStringLiteral("适应宽度"));
    menu.addSeparator();

    QUndoStack* stack = defectPanel_->undoStack();
    QAction* undo = menu.addAction(QStringLiteral("撤销"));
    undo->setEnabled(stack != nullptr && stack->canUndo());
    QAction* redo = menu.addAction(QStringLiteral("重做"));
    redo->setEnabled(stack != nullptr && stack->canRedo());

    QAction* chosen = menu.exec(globalPos);
    if (chosen == hide) {
        defectPanel_->setOverlaysHidden(!defectPanel_->overlaysHidden());
    } else if (chosen == fitWidth) {
        canvas_->fitToWidth();
    } else if (chosen == undo && stack != nullptr) {
        stack->undo();
    } else if (chosen == redo && stack != nullptr) {
        stack->redo();
    }
}


void ReviewPage::onEntered(bool hasRequestedImage) {
    if (actions_.tool.pan != nullptr) {
        actions_.tool.pan->setChecked(true);
        if (canvas_ != nullptr) {
            canvas_->setMeasureEnabled(false);
            canvas_->setOverlayDrawEnabled(false);
            canvas_->setToolMode(dr::ImageCanvas::ToolMode::kPan);
        }
    }

    if (hasRequestedImage) return;

    clearContext();
}

void ReviewPage::clearContext() {
    imageId_ = 0;
    record_ = QVariantMap{};
    image_ = dr::ImageData();
    spacing_ = dr::PixelSpacing();
    importedForm_ = ReviewForm{};
    if (canvas_ != nullptr) canvas_->clearImage();
    if (defectPanel_ != nullptr) defectPanel_->clear();
    emit statusMessage(QStringLiteral("请从「智能评片」或「历史任务」打开一张影像"));
}

// ❗ 切换影像前处理未确认的复核修改，再按 image_id 加载选中的记录。
void ReviewPage::loadImage(qint64 imageId) {
    if (defectPanel_ != nullptr && !resolvePendingChanges(QStringLiteral("切换影像"))) return;
    loadRecord(imageId);
}

bool ReviewPage::hasPendingChanges() const {
    return defectPanel_ != nullptr && defectPanel_->hasPendingChanges();
}

bool ReviewPage::resolvePendingChanges(const QString& context) {
    if (!hasPendingChanges()) return true;

    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(QStringLiteral("未确认的修改"));
    box.setText(QStringLiteral("「%1」前，当前复核还有未确认的修改。").arg(context));
    box.setInformativeText(QStringLiteral("未确认的改动只在内存里；选「确认修改」写入数据库，"
                              "或「放弃修改」丢弃。"));
    QPushButton* confirmButton = box.addButton(QStringLiteral("确认修改"), QMessageBox::AcceptRole);
    QPushButton* discardButton = box.addButton(QStringLiteral("放弃修改"), QMessageBox::DestructiveRole);
    box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.exec();

    if (box.clickedButton() == confirmButton) {
        defectPanel_->confirmChanges();
        return true;
    }
    if (box.clickedButton() == discardButton) {
        defectPanel_->discardChanges();
        return true;
    }
    return false;
}

// ❗ 按 image_id 读取影像和缺陷，解析原图及预览路径，然后异步解码原图并准备画布叠加框。
void ReviewPage::loadRecord(qint64 imageId) {
    if (repo_ == nullptr || imageId <= 0) return;

    const QVariantMap record = repo_->getImage(imageId);
    if (record.isEmpty()) {
        emit statusMessage(QStringLiteral("影像 #%1 不存在或已被删除").arg(imageId));
        return;
    }

    imageId_ = imageId;
    record_ = record;
    spacing_ = dr::PixelSpacing::fallbackDefault();


    defectPanel_->setSourceSize(record.value(QStringLiteral("width")).toInt(),
                                record.value(QStringLiteral("height")).toInt());

    const QString originalPath = repo_->imageAbsPath(record, false);
    const QString previewPath = repo_->imageAbsPath(record, true);

    if (originalPath.isEmpty() && previewPath.isEmpty()) {
        canvas_->clearImage();
        defectPanel_->clear();
        emit statusMessage(QStringLiteral("该影像的文件已丢失，无法复核"));
        return;
    }

    refreshOverlays();
    defectPanel_->setImage(record, repo_->listDefects(imageId_, true));


    loader_->load(imageId, originalPath, previewPath);
    emit statusMessage(QStringLiteral("正在载入 %1 …").arg(record.value(QStringLiteral("file_name")).toString()));
}

void ReviewPage::onPlaceholderReady(qint64 imageId, const QPixmap& pixmap) {
    if (imageId != imageId_) return;
    if (pixmap.isNull()) return;

    if (image_.isNull() || awaitingRaw_) {
        bool lossy = true;
        dr::ImageData promoted = dr::ImageData::fromQImage(pixmap.toImage(), &lossy);
        if (promoted.isNull()) return;
        promoted.setSpacing(spacing_);
        image_ = promoted;
        canvas_->setImage(image_);
        awaitingRaw_ = true;
        refreshOverlays();
    }
}

// ❗ 接收当前影像的原始灰度解码结果，设置画布像素间距并按原图坐标刷新缺陷框。
void ReviewPage::onRawReady(qint64 imageId, const dr::ImageData& image,
                            const dr::PixelSpacing& spacing, const QVariantMap& tags,
                            int windowWidth, int windowLevel, const QString& failed) {
    if (imageId != imageId_) return;
    awaitingRaw_ = false;

    if (image.isNull()) {
        emit statusMessage(QStringLiteral("原图解码失败：%1（当前显示的是压缩预览，尺寸不可信）")
                               .arg(failed));
        return;
    }

    image_ = image;
    spacing_ = spacing.isCalibrated() ? spacing : dr::PixelSpacing::fallbackDefault();
    image_.setSpacing(spacing_);
    image_.setSourcePath(record_.value(QStringLiteral("file_path")).toString());
    image_.setMeta(tags);

    canvas_->setImage(image_);
    canvas_->setSpacing(spacing_);
    if (windowWidth > 0) canvas_->setDefaultWindowLevel(windowWidth, windowLevel);
    refreshOverlays();

    emit statusMessage(failed.isEmpty()
                           ? QStringLiteral("原图就绪：%1×%2").arg(image.width()).arg(image.height())
                           : QStringLiteral("%1").arg(failed));
}

void ReviewPage::onLoadFailed(qint64 imageId, const QString& reason) {
    if (imageId != imageId_) return;
    emit statusMessage(QStringLiteral("影像载入失败：%1").arg(reason));
}


void ReviewPage::refreshOverlays() {
    if (defectPanel_ == nullptr) return;
    canvas_->setDefectOverlays(defectPanel_->toOverlays(&spacing_));
}

void ReviewPage::runCanvasUndoable(const QString& text, const std::function<void()>& action) {
    if (canvas_ == nullptr) {
        action();
        return;
    }
    const dr::ImageCanvas::ViewState before = canvas_->captureViewState();
    action();
    const dr::ImageCanvas::ViewState after = canvas_->captureViewState();
    if (before == after) return;
    if (defectPanel_ != nullptr && defectPanel_->undoStack() != nullptr) {
        defectPanel_->undoStack()->push(new CanvasViewCommand(canvas_, before, after, text));
    }
}

void ReviewPage::onDefectsChanged() {
    refreshOverlays();
    if (repo_ != nullptr && imageId_ > 0) record_ = repo_->getImage(imageId_);
}

void ReviewPage::onCanvasOverlayClicked(const QPointF& imagePos, int index) {
    Q_UNUSED(imagePos)
    if (index < 0) return;
    defectPanel_->setSelectedIndex(index, true);
}

void ReviewPage::onCanvasOverlayDrawn(const QPointF& topLeft, const QPointF& bottomRight) {
    if (imageId_ <= 0) {
        emit statusMessage(QStringLiteral("请先选择一张影像"));
        return;
    }

    dr::DefectOverlay drawn;
    drawn.cornerA = topLeft;
    drawn.cornerB = bottomRight;
    const dr::DefectOverlay inDataSpace =
        defectPanel_->viewToDataSpace(drawn, canvas_->quarterTurns(),
                                      canvas_->isMirroredHorizontally(),
                                      canvas_->isMirroredVertically());

    DefectBox box;
    box.xMin = std::min(inDataSpace.cornerA.x(), inDataSpace.cornerB.x());
    box.yMin = std::min(inDataSpace.cornerA.y(), inDataSpace.cornerB.y());
    box.xMax = std::max(inDataSpace.cornerA.x(), inDataSpace.cornerB.x());
    box.yMax = std::max(inDataSpace.cornerA.y(), inDataSpace.cornerB.y());
    if (box.xMax <= box.xMin || box.yMax <= box.yMin) return;

    QStringList classNames;
    if (repo_ != nullptr) {
        try {
            for (const QVariantMap& row : repo_->listDefectClasses()) {
                const QString name = row.value(QStringLiteral("name")).toString();
                if (!name.isEmpty() && !classNames.contains(name)) classNames << name;
            }
        } catch (const std::exception& error) {
            Logger::instance().app(QStringLiteral("WARNING"), QString::fromLatin1(kLogger),
                                   QStringLiteral("读取缺陷类别失败：%1")
                                       .arg(QString::fromUtf8(error.what())));
        }
    }

    DefectEditDialog::Initial initial;
    if (!classNames.isEmpty()) initial.className = classNames.first();
    DefectEditDialog dialog(classNames, initial,  false, this,
                             true);
    if (dialog.exec() != QDialog::Accepted ||
        dialog.action() != DefectEditDialog::Action::kSave) {
        emit statusMessage(QStringLiteral("已取消新增"));
        return;
    }
    const QString className = dialog.className();
    if (className.isEmpty()) {
        emit statusMessage(QStringLiteral("请先选择缺陷类别"));
        return;
    }
    const std::optional<int> severity = dialog.severity();
    const std::optional<bool> overLimit = dialog.overLimit();
    const QString source = dialog.source();

    dr::DefectOverlay viewBox;
    viewBox.cornerA = topLeft;
    viewBox.cornerB = bottomRight;
    if (defectPanel_->addDefect(className, viewBox, QString(), severity, overLimit, source) == 0) {
        return;
    }

    refreshOverlays();
    onDefectsChanged();
}

void ReviewPage::onCanvasOverlayMoved(int index, const QPointF& topLeft,
                                      const QPointF& bottomRight) {
    if (!requireImage(QStringLiteral("移动框"))) return;

    dr::DefectOverlay moved;
    moved.cornerA = topLeft;
    moved.cornerB = bottomRight;
    if (!defectPanel_->moveDefect(index, moved, QStringLiteral("画布拖拽校正框位置"))) {
        refreshOverlays();
    }
}

void ReviewPage::onCanvasOverlayResized(int index, const QPointF& topLeft,
                                        const QPointF& bottomRight) {
    if (!requireImage(QStringLiteral("调整框大小"))) return;

    dr::DefectOverlay resized;
    resized.cornerA = topLeft;
    resized.cornerB = bottomRight;
    if (!defectPanel_->moveDefect(index, resized, QStringLiteral("画布拖拽调整框大小"))) {
        refreshOverlays();
    }
}

void ReviewPage::onCanvasOverlayDoubleClicked(int index) {
    if (index < 0) return;
    defectPanel_->setSelectedIndex(index, true);
    defectPanel_->openEditor(index);
}

void ReviewPage::onCanvasOverlaysTransformed(int quarterTurns, bool flipH, bool flipV) {
    if (defectPanel_ != nullptr) defectPanel_->setViewTransform(quarterTurns, flipH, flipV);
}


bool ReviewPage::requireImage(const QString& action) {
    if (canvas_->hasImage()) return true;
    emit statusMessage(QStringLiteral("请先从「智能评片」或「历史任务」打开一张影像，"
                          "再使用「%1」").arg(action));
    return false;
}

void ReviewPage::onFitInView() {
    runCanvasUndoable(QStringLiteral("自适应大小"), [this] { canvas_->showWholeImage(); });
}

void ReviewPage::onResetView() {
    runCanvasUndoable(QStringLiteral("恢复原图"), [this] { canvas_->resetView(); });
    emit statusMessage(QStringLiteral("视图已还原"));
}
void ReviewPage::onIncreaseContrast() {
    runCanvasUndoable(QStringLiteral("增加对比度"), [this] {
        const dr::WindowLevelLut& lut = canvas_->lut();
        canvas_->setWindowLevel(int(lut.windowWidth() * 0.9 + 0.5), lut.windowLevel());
    });
}

void ReviewPage::onDecreaseContrast() {
    runCanvasUndoable(QStringLiteral("降低对比度"), [this] {
        const dr::WindowLevelLut& lut = canvas_->lut();
        canvas_->setWindowLevel(int(lut.windowWidth() * 1.1 + 0.5), lut.windowLevel());
    });
}
void ReviewPage::onInvert() {
    runCanvasUndoable(QStringLiteral("正负片"), [this] { canvas_->setInverted(!canvas_->isInverted()); });
    emit statusMessage(canvas_->isInverted() ? QStringLiteral("正片显示") : QStringLiteral("负片显示"));
}

void ReviewPage::onMirrorHorizontal() {
    if (!requireImage(QStringLiteral("水平镜像"))) return;
    runCanvasUndoable(QStringLiteral("水平镜像"), [this] { canvas_->mirrorHorizontal(); });
    emit statusMessage(QStringLiteral("已水平镜像"));
}
void ReviewPage::onRotateCcw() {
    if (!requireImage(QStringLiteral("逆时针旋转"))) return;
    runCanvasUndoable(QStringLiteral("逆时针旋转"), [this] { canvas_->rotateQuarter(-1); });
    emit statusMessage(QStringLiteral("已逆时针旋转 90°"));
}

void ReviewPage::onRotateCw() {
    if (!requireImage(QStringLiteral("顺时针旋转"))) return;
    runCanvasUndoable(QStringLiteral("顺时针旋转"), [this] { canvas_->rotateQuarter(1); });
    emit statusMessage(QStringLiteral("已顺时针旋转 90°"));
}

void ReviewPage::onCursorMoved(const QPointF& imagePos, int rawValue) {
    if (!canvas_->hasImage() || rawValue < 0) return;

    bool valid = false;
    const double mm = dr::Geometry::lengthMm(QPointF(0, 0), imagePos, spacing_, &valid);
    if (valid) {
        emit statusMessage(QStringLiteral("灰度 %1　(%2, %3) px　距左上角 %4 mm")
                               .arg(rawValue)
                               .arg(imagePos.x(), 0, 'f', 1)
                               .arg(imagePos.y(), 0, 'f', 1)
                               .arg(mm, 0, 'f', 2));
    } else {
        emit statusMessage(QStringLiteral("灰度 %1　(%2, %3) px　（像素间距未标定，尺寸不可信）")
                               .arg(rawValue)
                               .arg(imagePos.x(), 0, 'f', 1)
                               .arg(imagePos.y(), 0, 'f', 1));
    }
}


void ReviewPage::onToolTriggered(QAction* action) {
    if (action == nullptr) return;

    const dr::ToolBarBuilder::ToolActions& tool = actions_.tool;
    if (action == tool.pan) {
        canvas_->setOverlayDrawEnabled(false);
        canvas_->setToolMode(dr::ImageCanvas::ToolMode::kPan);
    } else if (action == tool.reviewBox) {
        canvas_->setOverlayDrawEnabled(true);
        canvas_->setToolMode(dr::ImageCanvas::ToolMode::kDraw);
    } else if (action == tool.ruler) {
        return;
    }
    emit statusMessage(QStringLiteral("当前工具：%1").arg(canvas_->toolModeName()));
}

void ReviewPage::clearActiveTool() {
    const dr::ToolBarBuilder::ToolActions& tool = actions_.tool;
    for (QAction* action : {tool.pan, tool.reviewBox, tool.ruler}) {
        if (action == nullptr) continue;
        const QSignalBlocker blocker(action);
        action->setChecked(false);
    }
    if (canvas_ == nullptr) return;
    canvas_->setMeasureEnabled(false);
    canvas_->setOverlayDrawEnabled(false);
    canvas_->setToolMode(dr::ImageCanvas::ToolMode::kInspect);
}

void ReviewPage::refreshToolbarIcons() {
    for (QToolBar* bar : toolBars()) dr::ToolBarBuilder::refreshIcons(bar, this);
}

void ReviewPage::setZoomStepPercent(int percent) {
    if (canvas_ != nullptr) canvas_->setWheelZoomStepPercent(percent);
}

void ReviewPage::onRulerToggled(bool checked) {
    canvas_->setMeasureEnabled(checked);
    if (checked) {
        emit statusMessage(QStringLiteral("直尺测距：在图上点第一个点，移动鼠标，再点第二个点。"
                              "右键清空，Esc 取消进行中的一条。"));
    } else {
        emit statusMessage(QStringLiteral("已退出直尺测距"));
    }
}

void ReviewPage::onGradeConfirmed() {
    if (repo_ != nullptr && imageId_ > 0) record_ = repo_->getImage(imageId_);
}

void ReviewPage::onExportAs() {
    if (!requireImage(QStringLiteral("另存为"))) return;

    if (image_.isNull() || !canvas_->hasImage()) {
        QMessageBox::warning(this, QStringLiteral("无法导出"),
                             QStringLiteral("原图尚未解码完成（当前只有压缩预览图）。\n"
                                "请等状态栏提示「原图就绪」后再导出。"));
        return;
    }

    const QString baseName = QFileInfo(
                                 record_.value(QStringLiteral("file_name")).toString())
                                 .completeBaseName();
    const QString directory =
        QDir(QFileInfo(repo_->imageAbsPath(record_, false)).absolutePath()).absolutePath();

    const QString filter = QStringLiteral("PNG 图片 (*.png);;JPEG 图片 (*.jpg);;BMP 图片 (*.bmp);;"
                              "TIFF 图片 (*.tif *.tiff)");
    const QString chosen = QFileDialog::getSaveFileName(
        this, QStringLiteral("另存为图片（同时导出同名标注 JSON）"),
        QDir(directory).filePath(baseName + QStringLiteral(".png")), filter);
    if (chosen.trimmed().isEmpty()) return;

    dr::io::ExportOptions options;
    if (!dr::io::exportFormatFromExtension(QFileInfo(chosen).suffix(), &options.format)) {
        QMessageBox::warning(this, QStringLiteral("无法导出"),
                             QStringLiteral("无法从文件名判断导出格式：%1\n\n"
                                "请用扩展名指定，如 a.png / a.jpg / a.tif。")
                                 .arg(QFileInfo(chosen).fileName()));
        return;
    }
    options.bitDepth16 = options.format == dr::io::ExportFormat::kTiff;
    options.burnOverlays = true;

    if (!options.bitDepth16 &&
        !ExportOptionsDialog::ask(this, &options.burnOverlays, &options.burnText)) {
        return;
    }

    const int defectCount = defectPanel_->defects().size();

    const QImage rendered = options.bitDepth16
                                ? dr::io::renderGray16(image_)
                                : dr::io::renderDisplayImage(
                                      image_, canvas_->lut(),
                                      defectPanel_->toOverlays(&spacing_),
                                      options.burnOverlays, defectPanel_->selectedIndex(),
                                      options.burnText);

    ReviewDocument document = buildReviewDocument();
    document.imagePath = dr::io::exportImageFileName(chosen, options.format);
    document.bitDepth = options.bitDepth16 ? 16 : 8;
    const dr::io::ExportResult result = dr::io::exportImageAndJson(
        chosen, options, rendered,
        QString::fromUtf8(
            QJsonDocument(::weld::buildReviewDocument(document)).toJson(QJsonDocument::Indented)));
    if (!result.ok) {
        QMessageBox::warning(this, QStringLiteral("导出失败"), result.error);
        return;
    }

    emit statusMessage(QStringLiteral("已导出 %1 条缺陷：%2（%3 KB）＋ %4")
                           .arg(defectCount)
                           .arg(QFileInfo(result.imagePath).fileName())
                           .arg(result.imageBytes / 1024)
                           .arg(QFileInfo(result.jsonPath).fileName()));
}

ReviewDocument ReviewPage::buildReviewDocument() const {
    ReviewDocument document;
    document.imagePath = record_.value(QStringLiteral("file_name")).toString();
    document.width = record_.value(QStringLiteral("width")).toInt();
    document.height = record_.value(QStringLiteral("height")).toInt();
    document.bitDepth = 16;

    document.spacing.x = spacing_.xMillimeters();
    document.spacing.y = spacing_.yMillimeters();
    document.spacing.unit = spacing_.unit().isEmpty() ? QStringLiteral("mm") : spacing_.unit();
    document.spacing.calibrated = spacing_.isCalibrated();

    document.form = importedForm_;
    if (!defectPanel_->standard().isEmpty()) {
        document.form.standard = defectPanel_->standard();
    }
    document.form.verdict = defectPanel_->grade();
    document.form.qualityGrade = defectPanel_->grade();
    if (!record_.value(QStringLiteral("remark")).toString().isEmpty()) {
        document.form.remark = record_.value(QStringLiteral("remark")).toString();
    }

    if (canvas_ != nullptr) {
        document.view.zoom = canvas_->zoom();
        document.view.windowWidth = canvas_->windowWidth();
        document.view.windowLevel = canvas_->windowLevel();
        document.view.rotation = canvas_->quarterTurns();
        document.view.hFlip = canvas_->isMirroredHorizontally();
        document.view.vFlip = canvas_->isMirroredVertically();
        document.view.inverted = canvas_->isInverted();
    }

    const QVector<dr::DefectOverlay> overlays = defectPanel_->toOverlays(&spacing_);
    const QVector<QVariantMap> rows = defectPanel_->defects();
    document.shapes.reserve(overlays.size());
    for (int index = 0; index < overlays.size(); ++index) {
        const dr::DefectOverlay& overlay = overlays.at(index);
        const QRectF rect = overlay.rect();

        ReviewShape shape;
        shape.label = overlay.label;
        shape.quality = overlay.label2;
        shape.isRuler = false;
        shape.xMin = rect.left();
        shape.yMin = rect.top();
        shape.xMax = rect.right();
        shape.yMax = rect.bottom();

        if (index < rows.size()) {
            const QVariantMap& row = rows.at(index);
            shape.id = int(defectId(row));
            shape.flags = row;
            const std::optional<int> level = optIntField(row, "severity_level");
            if (level.has_value()) shape.quality = QString::number(*level);
            const double lengthMm = row.value(QStringLiteral("length_mm")).toDouble();
            if (lengthMm > 0.0) {
                shape.quantityParam = QStringLiteral("长度");
                shape.quantityValue = lengthMm;
                shape.quantityUnit = QStringLiteral("mm");
            }
        }
        document.shapes.append(shape);
    }
    return document;
}


void ReviewPage::applyReviewViewState(const ReviewViewState& view) {
    if (canvas_ == nullptr || !canvas_->hasImage()) return;

    const int current = canvas_->quarterTurns();
    const int delta = ((view.rotation - current) % 4 + 4) % 4;
    if (delta != 0) canvas_->rotateQuarter(delta);

    if (canvas_->isMirroredHorizontally() != view.hFlip) canvas_->mirrorHorizontal();
    if (canvas_->isMirroredVertically() != view.vFlip) canvas_->mirrorVertical();
    canvas_->setInverted(view.inverted);

    if (view.windowWidth > 0) canvas_->setWindowLevel(view.windowWidth, view.windowLevel);
    if (view.zoom > 0.0) canvas_->setZoom(view.zoom);

    defectPanel_->setViewTransform(canvas_->quarterTurns(),
                                   canvas_->isMirroredHorizontally(),
                                   canvas_->isMirroredVertically());
    refreshOverlays();
}


void ReviewPage::onShowTags() {
    if (!requireImage(QStringLiteral("DICOM Tag 信息"))) return;

    dr::TagViewerDialog dialog(this);
    QString summary = QStringLiteral("文件：%1\n尺寸：%2 × %3 px　位深：16 bit\n像素间距：%4")
                          .arg(QFileInfo(record_.value(QStringLiteral("file_name"))
                                             .toString())
                               .fileName())
                          .arg(image_.width())
                          .arg(image_.height())
                          .arg(spacing_.isCalibrated()
                                   ? QStringLiteral("%1（%2）")
                                         .arg(spacing_.toDisplayString(),
                                              pixelSpacingSourceName(spacing_.source()))
                                   : QStringLiteral("未标定"));

    dialog.setTags(image_.meta(), summary);
    connect(&dialog, &dr::TagViewerDialog::statusMessage, this, &ReviewPage::statusMessage);
    dialog.exec();
}
}