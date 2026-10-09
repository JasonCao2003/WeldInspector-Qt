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
#include <QMessageBox>
#include <QShowEvent>
#include <QSplitter>
#include <QToolBar>
#include <QVBoxLayout>

#include <algorithm>

#include "app/config.h"
#include "app/logging.h"
#include "core/labelme_json.h"
#include "app/language.h"
#include "app/ui_settings.h"
#include "core/review_document.h"
#include "core/labelme_json.h"
#include "app/language.h"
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
#include "ui/review/DefectFields.h"
#include "ui/review/DefectPanel.h"
#include "ui/main_window.h"
#include "ui/review/ReviewImageLoader.h"

namespace weld {
namespace {

constexpr const char* kLogger = "weldinspector.ui.review";

/// 属性面板宽度。
// ⚠️ 340 → 380：英文文案普遍比中文长 40%~70%（「保存修改」(4 字)
//    对应 "Save Changes"）。宽度不变的话按钮文字会被截成
//    「ve Chang」「» False Po」，一眼看去像界面坏了。
constexpr int kPropertyPanelWidth = 380;

}  // namespace

// -- 生命周期 ----------------------------------------------------------------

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
    // ⚠️ 必须在 connectPanels() **之后**：setLanguage / setCrosshairVisible
    //    这些 setter 会发信号，信号槽还没连上时它们会被丢掉，界面与
    //    QSettings 就不一致了。
    applyPersistedUiSettings();

}

ReviewPage::~ReviewPage() {
    // ⚠️ 必须先等解码线程收工：ReviewImageLoader 析构里会等，但那时
    //    本页的成员（canvas_ / defectPanel_）已经开始析构了。
    if (loader_) loader_->waitForFinished();
}

// -- 构建 --------------------------------------------------------------------

void ReviewPage::buildUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ⚠️ 工具栏必须在**布局最前面**（Prompt §3.1：标题栏 → 工具栏 → 三栏
    //    → 状态栏）。早先的版本只在 buildToolBars() 里拿到指针就完事，
    //    从没 addWidget 进布局 —— 工具栏因此**完全不显示**，而单元测试与
    //    编译全绿，因为对象确实存在。
    for (QToolBar* bar : buildToolBars()) root->addWidget(bar);

    canvas_ = new dr::ImageCanvas(this);

    propertyPanel_ = new dr::PropertyPanel(this);
    propertyPanel_->setFixedWidth(kPropertyPanelWidth);

    defectPanel_ = new DefectPanel(this);
    // ⚠️ 「缺陷复核」放在**第一个**页签：复核员打开这一页九成时间在改缺陷，
    //    不该先点一下页签才能开始干活。
    propertyPanel_->insertExternalTab(0, tr("缺陷复核"), defectPanel_);
    // ⚠️ insertTab 之后 Qt 会把当前页签切到**新插入**的那个（下标变了，
    //    内容跟着换了）。显式设回 0，否则打开页面时停在「评片信息」上，
    //    而复核员九成时间在改缺陷 —— 白点一次。
    propertyPanel_->setCurrentTab(0);

    // ⚠️ **只有两栏**：画布（左）+ 属性面板（右）。
    //
    //    这里原本还有第三个「复核影像」列表。删掉的理由：人工复核**不是
    //    选片入口** —— 影像由上游页面带过来（「智能评片」的检测结果、
    //    「历史任务」的记录），而那两个入口本来就都能点进人工复核。
    //    页内再放一份列表等于同一个动作有三个入口，而多出来的那一栏
    //    会一直占着 300px，把画布挤窄（4096px 的片子少看一圈）。
    // ⚠️ 顺序：**画布在左、属性面板在右**。
    //    属性的那点信息量（几行读数 + 一列按钮）不需要占着离手最近的
    //    位置；而画布越宽越好看片子。放在右边之后，读图区直接从
    //    左边第一栏开始，视线起点与图片左上角对齐。
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(canvas_);
    splitter->addWidget(propertyPanel_);
    // 画布吃掉剩余空间，属性面板固定宽度。
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 0);
    splitter->setChildrenCollapsible(false);
    root->addWidget(splitter, 1);

    // 直接点导航进来时没有片子 —— 给一句「下一步该去哪」的提示，
    // 而不是留一块纯黑。画布不知道上游是哪些页面，提示语由这里注入。
    canvas_->setEmptyHint(tr("未载入影像\n请从「智能评片」的检测结果，"
                             "或「历史任务」的记录中打开一张影像"));
    canvas_->clearImage();
}

QList<QToolBar*> ReviewPage::buildToolBars() {
    const QList<QToolBar*> bars = dr::ToolBarBuilder::build(this, this, &actions_);
    // ⚠️ 只有一行。裁剪到 13 项后放得下，两行会让画布白白少一行高度。
    if (!bars.isEmpty()) bar_ = bars.at(0);

    // ⚠️ 加进**本页布局**，而不是 QMainWindow::addToolBar()。
    //    本页是 centralWidget 里的一个普通 widget，不是顶层窗口；
    //    挂到 QMainWindow 上工具栏会浮在窗口最外层，且不受 splitter
    //    与导航切换控制 —— 切到「智能评片」页时它还杵在那里。
    for (QToolBar* bar : bars) {
        bar->setVisible(true);
        // 图标按钮为主（13 项带文字要 900px 以上），文字进 ToolTip。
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

    // -- 第一行：看图 / 调图 / 导出（8 项）--------------------------------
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

    // -- 第二行：画布操作（3 项）------------------------------------------
    // ⚠️ 直尺用 toggled 而**不是** triggered：它是可勾选的开关，
    //    连到 triggered 上，用户点一下「隐藏」再点一下「显示」，
    //    第二次会走 triggered 把它又设成隐藏 —— 永远关不掉。
    if (tool.ruler != nullptr) {
        connect(tool.ruler, &QAction::toggled, this, &ReviewPage::onRulerToggled);
    }
    // 模式类工具（拖动画布 / 框选区域）走互斥组。
    if (actions_.toolGroup != nullptr) {
        connect(actions_.toolGroup, &QActionGroup::triggered, this, &ReviewPage::onToolTriggered);
    }

    // 默认选中「框选区域」—— 复核页最高频的动作就是画框补录漏检。
    if (tool.reviewBox != nullptr) tool.reviewBox->setChecked(true);
}

void ReviewPage::applyPersistedUiSettings() {
    if (propertyPanel_ == nullptr) return;

    // ⚠️ 语言只**显示**当前值，不在这里安装翻译器 —— 装翻译器必须在
    //    建控件之前（见 main.cpp）。改语言要重启，这里只是让下拉框
    //    反映真实状态，不要显示成「简体中文」而实际跑在英文下。
    propertyPanel_->setLanguage(AppLanguage::displayName(AppLanguage::current()));
    propertyPanel_->setDefaultPixelSpacing(UiSettings::defaultPixelSpacing());
    propertyPanel_->setCrosshairVisible(UiSettings::crosshairVisible());
    propertyPanel_->setRulerSyncEnabled(UiSettings::rulerSync());

    if (canvas_ != nullptr) {
        canvas_->setCrosshairVisible(UiSettings::crosshairVisible());
        canvas_->setRulersVisible(UiSettings::rulerSync());
        if (actions_.tool.ruler != nullptr) {
            // 用 setChecked 而不是 trigger：trigger 会再走一遍槽，
            // 把刚设好的状态又写回设置。
            const QSignalBlocker blocker(actions_.tool.ruler);
            actions_.tool.ruler->setChecked(UiSettings::rulerSync());
        }
    }
}

void ReviewPage::connectPanels() {

    connect(canvas_, &dr::ImageCanvas::viewStateChanged, this,
            &ReviewPage::onViewStateChanged);
    connect(canvas_, &dr::ImageCanvas::cursorImageMoved, this, &ReviewPage::onCursorMoved);
    connect(canvas_, &dr::ImageCanvas::overlayClicked, this,
            &ReviewPage::onCanvasOverlayClicked);
    connect(canvas_, &dr::ImageCanvas::overlayDrawn, this, &ReviewPage::onCanvasOverlayDrawn);
    connect(canvas_, &dr::ImageCanvas::overlayMoved, this, &ReviewPage::onCanvasOverlayMoved);
    connect(canvas_, &dr::ImageCanvas::overlayResized, this,
            &ReviewPage::onCanvasOverlayResized);
    // ⚠️ 只连还会被触发的信号。测量类（吸管 / 黑度计 / 长度 / 局部 W/L）
    //    的工具已从工具栏移除但仍留在画布上；不连它们的 handler 会留下
    //    悬空连接，将来重构时极难查。
    connect(canvas_, &dr::ImageCanvas::overlayDoubleClicked, this,
            &ReviewPage::onCanvasOverlayDoubleClicked);
    connect(canvas_, &dr::ImageCanvas::spacingCalibrationLineDrawn, this,
            &ReviewPage::onSpacingLineDrawn);
    connect(canvas_, &dr::ImageCanvas::spacingCalibrationCancelled, this, [this] {
        emit statusMessage(tr("已取消像素间距标定"));
    });
    connect(canvas_, &dr::ImageCanvas::overlaysTransformed, this,
            &ReviewPage::onCanvasOverlaysTransformed);

    connect(loader_.get(), &ReviewImageLoader::placeholderReady, this,
            &ReviewPage::onPlaceholderReady);
    connect(loader_.get(), &ReviewImageLoader::rawReady, this, &ReviewPage::onRawReady);
    connect(loader_.get(), &ReviewImageLoader::loadFailed, this, &ReviewPage::onLoadFailed);

    connect(defectPanel_, &DefectPanel::selectionChanged, this,
            [this](int index) { canvas_->setSelectedOverlay(index); });
    connect(defectPanel_, &DefectPanel::defectsChanged, this, &ReviewPage::onDefectsChanged);
    connect(defectPanel_, &DefectPanel::gradeConfirmed, this, &ReviewPage::onGradeConfirmed);
    connect(defectPanel_, &DefectPanel::calibrateRequested, this,
            &ReviewPage::onCalibrateRequested);
    connect(defectPanel_, &DefectPanel::importRequested, this, &ReviewPage::onImportRequested);
    connect(defectPanel_, &DefectPanel::exportRequested, this, &ReviewPage::exportCurrent);
    connect(defectPanel_, &DefectPanel::changelogRequested, this,
            &ReviewPage::onChangelogRequested);
    connect(defectPanel_, &DefectPanel::statusMessage, this, &ReviewPage::statusMessage);

    // -- 属性面板 → 画布 / 持久化 -------------------------------------------
    connect(propertyPanel_, &dr::PropertyPanel::defaultPixelSpacingChanged, this,
            [this](double millimetersPerPixel) {
                UiSettings::setDefaultPixelSpacing(millimetersPerPixel);
                // ⚠️ 默认间距只在**当前影像未标定**时套用。已经标定过的
                //    影像有实测值，用默认值覆盖会让那份标定白做，
                //    而且长度读数整个变掉。
                if (spacing_.isCalibrated()) return;
                spacing_ = dr::PixelSpacing(millimetersPerPixel, millimetersPerPixel,
                                            QStringLiteral("mm"),
                                            dr::PixelSpacing::Source::kDefault);
                if (canvas_ != nullptr) canvas_->setSpacing(spacing_);
                refreshOverlays();
            });
    connect(propertyPanel_, &dr::PropertyPanel::languageChanged, this,
            [this](const QString& displayName) {
                const QString code = AppLanguage::codeForDisplayName(displayName);
                if (code.isEmpty()) return;
                if (code == AppLanguage::current()) return;
                AppLanguage::setCurrent(code);
                // ⚠️ 不在这里装翻译器。Qt 的翻译在控件构造时查表，
                //    运行中换翻译器只会让**新**建的控件变语言，
                //    界面上半中半英 —— 比不切更糟。明确要求重启。
                QMessageBox::information(
                    this, tr("界面语言"),
                    tr("界面语言已切换为「%1」。\n\n请重启程序使设置生效。")
                        .arg(AppLanguage::displayName(code)));
                emit statusMessage(tr("界面语言已保存，重启后生效"));
            });
    connect(propertyPanel_, &dr::PropertyPanel::crosshairVisibleChanged, this,
            [this](bool visible) {
                UiSettings::setCrosshairVisible(visible);
                canvas_->setCrosshairVisible(visible);
            });
    connect(propertyPanel_, &dr::PropertyPanel::rulerSyncChanged, this,
            [this](bool enabled) {
                UiSettings::setRulerSync(enabled);
                canvas_->setRulersVisible(enabled);
                if (actions_.tool.ruler != nullptr) {
                    const QSignalBlocker blocker(actions_.tool.ruler);
                    actions_.tool.ruler->setChecked(enabled);
                }
            });

    if (defectPanel_ != nullptr) defectPanel_->setDataLayer(db_, repo_);
}

void ReviewPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    // ⚠️ 这里**不**再刷新任何列表 —— 人工复核已经没有列表了。
    //    影像由上游页面通过 loadImage() 带进来。
}

// -- 影像加载 ----------------------------------------------------------------

void ReviewPage::onEntered(bool hasRequestedImage) {
    if (hasRequestedImage) return;

    // 直接点导航进来（没有带 imageId）：按约定「什么都不显示」。
    // 但要把**上一张的上下文清干净** —— 留着的话用户看到的是
    // 上一张的缺陷框与等级，会以为自己点错了片子；更糟的是随后的
    // 编辑会写到上一张的头上。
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
    if (propertyPanel_ != nullptr) {
        propertyPanel_->setDefectCount(0);
        propertyPanel_->setNonConformCount(0);
        // 影像没了，尺寸 / 位深 / 间距 / W/L 全是空 —— 留着上一张的读数
        // 比留个「—」更危险。
        propertyPanel_->setImage(nullptr);
        propertyPanel_->setWindowLevel(0, 0);
    }
    emit statusMessage(tr("请从「智能评片」或「历史任务」打开一张影像"));
}

void ReviewPage::loadImage(qint64 imageId) {
    loadRecord(imageId);
}

void ReviewPage::loadRecord(qint64 imageId) {
    if (repo_ == nullptr || imageId <= 0) return;

    const QVariantMap record = repo_->getImage(imageId);
    if (record.isEmpty()) {
        emit statusMessage(tr("影像 #%1 不存在或已被删除").arg(imageId));
        return;
    }

    imageId_ = imageId;
    record_ = record;
    spacing_ = spacingFromRecord(record);

    // ⚠️ 换图要把「能否画框」复位。上一张若停在「拖动画布」工具上，
    //    在这张图上随手一拖就是平移 —— 复核员会以为画不出框。
    //    直尺是**开关**不是模式，换图不该动它：评审员通常开着一把标尺
    //    连续看几十张。
    if (actions_.tool.reviewBox != nullptr) actions_.tool.reviewBox->setChecked(true);
    canvas_->setOverlayDrawEnabled(true);
    canvas_->setToolMode(dr::ImageCanvas::ToolMode::kDraw);

    // 告知面板原始尺寸：坐标反算（补录漏检、旋转后保存）都要用它。
    defectPanel_->setSourceSize(record.value(QStringLiteral("width")).toInt(),
                                record.value(QStringLiteral("height")).toInt());

    const QString originalPath = repo_->imageAbsPath(record, false);
    const QString previewPath = repo_->imageAbsPath(record, true);

    if (originalPath.isEmpty() && previewPath.isEmpty()) {
        canvas_->clearImage();
        defectPanel_->clear();
        emit statusMessage(tr("该影像的文件已丢失，无法复核"));
        return;
    }

    // 先用缺陷表把叠加框摆出来（不等解码）—— 复核员立刻能看到「这张图
    // 上 AI 标了哪些缺陷」，解码在后台并行进行。
    refreshOverlays();
    defectPanel_->setImage(record, repo_->listDefects(imageId_, true));

    // 尺寸信息先行（来自 DB 记录），raw 到了再用真值覆盖。
    if (!record.value(QStringLiteral("width")).isNull()) {
        propertyPanel_->setWindowLevel(canvas_->windowWidth(), canvas_->windowLevel());
    }

    loader_->load(imageId, originalPath, previewPath);
    emit statusMessage(tr("正在载入 %1 …").arg(record.value(QStringLiteral("file_name")).toString()));
}

dr::PixelSpacing ReviewPage::spacingFromRecord(const QVariantMap& record) const {
    const QVariant mm = record.value(QStringLiteral("pixel_size_mm"));
    if (!mm.isValid() || mm.isNull() || mm.toDouble() <= 0.0) return {};
    // 来源标成 kProjectFile：间距是用户在人工复核标定的，属于「项目数据」。
    return dr::PixelSpacing(mm.toDouble(), mm.toDouble(), QStringLiteral("mm"),
                            dr::PixelSpacing::Source::kProjectFile);
}

void ReviewPage::onPlaceholderReady(qint64 imageId, const QPixmap& pixmap) {
    if (imageId != imageId_) return;
    if (pixmap.isNull()) return;

    // ⚠️ 占位图**不覆盖**已解码好的 16bit：切图时旧图的 raw 可能还在，
    //    用预览盖回去会让用户看到清晰度倒退。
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

void ReviewPage::onRawReady(qint64 imageId, const dr::ImageData& image,
                            const dr::PixelSpacing& spacing, const QVariantMap& tags,
                            const QString& failed) {
    if (imageId != imageId_) return;
    awaitingRaw_ = false;

    if (image.isNull()) {
        // 解码失败：保留占位图，标红，并明确告知原因。
        emit statusMessage(tr("原图解码失败：%1（当前显示的是压缩预览，尺寸不可信）")
                               .arg(failed));
        propertyPanel_->setDensityReading(tr("原图不可用，无法标定"));
        return;
    }

    image_ = image;
    // ⚠️ 优先级：DB 里的人工标定 > DICOM Tag。人工标定的值可能与
    //    设备记录不同（换过放大倍率），不能被 Tag 覆盖。
    spacing_ = spacing_.isCalibrated() ? spacing_ : spacing;
    image_.setSpacing(spacing_);
    image_.setSourcePath(record_.value(QStringLiteral("file_path")).toString());
    image_.setMeta(tags);

    canvas_->setImage(image_);
    canvas_->setSpacing(spacing_);
    propertyPanel_->setImage(&image_);
    propertyPanel_->setDensityReading(
        spacing_.isCalibrated() ? tr("间距已标定") : tr("间距未标定，黑度不可计算"));
    // ⚠️ 必须重刷叠加框：占位图阶段的叠加是按 DB 尺寸摆的，
    //    raw 尺寸可能不同（预览图与原图分辨率不一致时）。
    refreshOverlays();

    emit statusMessage(failed.isEmpty()
                           ? tr("原图就绪：%1×%2").arg(image.width()).arg(image.height())
                           : tr("%1").arg(failed));
}

void ReviewPage::onLoadFailed(qint64 imageId, const QString& reason) {
    if (imageId != imageId_) return;
    emit statusMessage(tr("影像载入失败：%1").arg(reason));
}

// -- 叠加框 ------------------------------------------------------------------

void ReviewPage::refreshOverlays() {
    if (defectPanel_ == nullptr) return;
    canvas_->setDefectOverlays(defectPanel_->toOverlays(&spacing_));
}

void ReviewPage::onDefectsChanged() {
    refreshOverlays();
    // 评定结论变了 → 重新读一遍记录（导出时要用到最新的等级）。
    if (repo_ != nullptr && imageId_ > 0) record_ = repo_->getImage(imageId_);
}

void ReviewPage::onCanvasOverlayClicked(const QPointF& imagePos, int index) {
    Q_UNUSED(imagePos)
    defectPanel_->setSelectedIndex(index, true);
}

void ReviewPage::onCanvasOverlayDrawn(const QPointF& topLeft, const QPointF& bottomRight) {
    if (imageId_ <= 0) {
        emit statusMessage(tr("请先选择一张影像"));
        return;
    }

    // ⚠️ 画布坐标 → 数据层坐标。视图可能已旋转 / 镜像过，而 DB 里存的一直
    //    是**原始图像坐标**。忘了反算 → 补录的漏检框会落在旋转后的位置上，
    //    存回 DB 后与像素完全错位，且导出 JSON 时才被发现。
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

    // 选类别。候选取自当前影像上已出现的类别 —— 多数片子缺陷类型一致，
    // 比弹一个空对话框快得多。
    QStringList candidates;
    for (const dr::DefectOverlay& overlay : defectPanel_->toOverlays(nullptr)) {
        if (!overlay.label.isEmpty() && !candidates.contains(overlay.label)) {
            candidates << overlay.label;
        }
    }
    if (candidates.isEmpty()) candidates << QStringLiteral("未分类");

    bool accepted = false;
    const QString className =
        QInputDialog::getItem(this, tr("新增漏检"), tr("缺陷类别"), candidates, 0, true,
                              &accepted);
    if (!accepted || className.isEmpty()) {
        emit statusMessage(tr("已取消新增"));
        return;
    }

    // ⚠️ 局部变量别叫 box：同文件里还有 weld::DefectBox，会撞名。
    dr::DefectOverlay viewBox;
    viewBox.cornerA = topLeft;
    viewBox.cornerB = bottomRight;
    if (defectPanel_->addDefect(className, viewBox, tr("画布补录漏检")) == 0) return;

    refreshOverlays();
    onDefectsChanged();
}

void ReviewPage::onCanvasOverlayMoved(int index, const QPointF& topLeft,
                                      const QPointF& bottomRight) {
    if (!requireImage(tr("移动框"))) return;

    dr::DefectOverlay moved;
    moved.cornerA = topLeft;
    moved.cornerB = bottomRight;
    // 拖回原位 / 写入失败时 moveDefect 返回 false。**必须把画布刷回
    // 数据库里的位置**：留着用户拖到的位置，画布、表格、数据库三方
    // 就不一致了，用户会以为改动已经保存。
    if (!defectPanel_->moveDefect(index, moved, tr("画布拖拽校正框位置"))) {
        refreshOverlays();
    }
}

void ReviewPage::onCanvasOverlayResized(int index, const QPointF& topLeft,
                                        const QPointF& bottomRight) {
    if (!requireImage(tr("调整框大小"))) return;

    // 与「移动」走同一条落库路径（都是「写一个框」），但**理由不同** ——
    // 变更历史里要能看出复核员是在校正定位还是在改框的大小。
    // 后者往往意味着 AI 只框住了缺陷的一部分。
    dr::DefectOverlay resized;
    resized.cornerA = topLeft;
    resized.cornerB = bottomRight;
    if (!defectPanel_->moveDefect(index, resized, tr("画布拖拽调整框大小"))) {
        // 缩放后可能与原框完全重合（例如只拖了一个像素），那不是失败；
        // 但仍要把画布刷回库里的值，免得屏幕停在用户拖到的位置。
        refreshOverlays();
    }
}

void ReviewPage::onCanvasOverlayDoubleClicked(int index) {
    propertyPanel_->setCurrentTab(0);
    defectPanel_->setSelectedIndex(index, true);
}

void ReviewPage::onCanvasOverlaysTransformed(int quarterTurns, bool flipH, bool flipV) {
    // 画布已把叠加框映射过了；**数据层仍存原始坐标**，
    // 所以这里只把变换量同步给 DefectPanel，让它下次算 mm 时反算回去。
    if (defectPanel_ != nullptr) defectPanel_->setViewTransform(quarterTurns, flipH, flipV);
}

// -- 视图类工具 --------------------------------------------------------------

bool ReviewPage::requireImage(const QString& action) {
    if (canvas_->hasImage()) return true;
    emit statusMessage(tr("请先从「智能评片」或「历史任务」打开一张影像，"
                          "再使用「%1」").arg(action));
    return false;
}

void ReviewPage::onFitInView() {
    canvas_->showWholeImage();
}

void ReviewPage::onResetView() {
    canvas_->resetView();
    emit statusMessage(tr("视图已还原"));
}
void ReviewPage::onIncreaseContrast() {
    const dr::WindowLevelLut& lut = canvas_->lut();
    canvas_->setWindowLevel(int(lut.windowWidth() * 0.9 + 0.5), lut.windowLevel());
}

void ReviewPage::onDecreaseContrast() {
    const dr::WindowLevelLut& lut = canvas_->lut();
    canvas_->setWindowLevel(int(lut.windowWidth() * 1.1 + 0.5), lut.windowLevel());
}
void ReviewPage::onInvert() {
    canvas_->setInverted(!canvas_->isInverted());
    emit statusMessage(canvas_->isInverted() ? tr("正片显示") : tr("负片显示"));
}

void ReviewPage::onMirrorHorizontal() {
    if (!requireImage(tr("水平镜像"))) return;
    canvas_->mirrorHorizontal();
    emit statusMessage(tr("已水平镜像"));
}
void ReviewPage::onRotateCcw() {
    if (!requireImage(tr("逆时针旋转"))) return;
    // ⚠️ 不需要在这里同步 DefectPanel 的变换量，也不需要重刷叠加框：
    //    画布在 rotateQuarter() 里已经重排了像素、映射了叠加框，并发出
    //    overlaysTransformed —— 那个信号由 onCanvasOverlaysTransformed
    //    接手。在这里再做一遍等于把同一件事做两次，而且两份代码一旦
    //    不同步就会出现「框动了两遍」。
    canvas_->rotateQuarter(-1);
    emit statusMessage(tr("已逆时针旋转 90°"));
}

void ReviewPage::onRotateCw() {
    if (!requireImage(tr("顺时针旋转"))) return;
    canvas_->rotateQuarter(1);
    emit statusMessage(tr("已顺时针旋转 90°"));
}

void ReviewPage::onViewStateChanged(double zoom, int windowWidth, int windowLevel) {
    Q_UNUSED(zoom)
    propertyPanel_->setWindowLevel(windowWidth, windowLevel);
}

void ReviewPage::onCursorMoved(const QPointF& imagePos, int rawValue) {
    if (!canvas_->hasImage() || rawValue < 0) return;

    bool valid = false;
    const double mm = dr::Geometry::lengthMm(QPointF(0, 0), imagePos, spacing_, &valid);
    if (valid) {
        emit statusMessage(tr("灰度 %1　(%2, %3) px　距左上角 %4 mm")
                               .arg(rawValue)
                               .arg(imagePos.x(), 0, 'f', 1)
                               .arg(imagePos.y(), 0, 'f', 1)
                               .arg(mm, 0, 'f', 2));
    } else {
        emit statusMessage(tr("灰度 %1　(%2, %3) px　（像素间距未标定，尺寸不可信）")
                               .arg(rawValue)
                               .arg(imagePos.x(), 0, 'f', 1)
                               .arg(imagePos.y(), 0, 'f', 1));
    }
}

// -- 工具类（第 2 行工具栏）---------------------------------------------------

void ReviewPage::onToolTriggered(QAction* action) {
    if (action == nullptr) return;

    const dr::ToolBarBuilder::ToolActions& tool = actions_.tool;
    if (action == tool.pan) {
        canvas_->setOverlayDrawEnabled(false);
        canvas_->setToolMode(dr::ImageCanvas::ToolMode::kPan);
    } else if (action == tool.reviewBox) {
        canvas_->setOverlayDrawEnabled(true);
        canvas_->setToolMode(dr::ImageCanvas::ToolMode::kDraw);
    }
    emit statusMessage(tr("当前工具：%1").arg(canvas_->toolModeName()));
}

void ReviewPage::onRulerToggled(bool checked) {
    canvas_->setRulersVisible(checked);
    // 属性面板里也有一个「同步标尺」勾选框，两处保持一致。
    propertyPanel_->setRulerSyncEnabled(checked);

    // ⚠️ 标尺需要像素间距才能画出 mm 刻度。没标定却把开关打开，
    //    用户会看到一条空白标尺 —— 看起来像工具坏了。
    //    说清楚「为什么没刻度」比默默不画要好得多。
    if (checked && !spacing_.isCalibrated()) {
        emit statusMessage(tr("直尺已打开，但像素间距未标定，画不出 mm 刻度。"
                              "请在右栏「缺陷复核」页点击「间距标定」，"
                              "或在属性面板里设置默认间距。"));
    } else {
        emit statusMessage(checked ? tr("直尺已打开") : tr("直尺已关闭"));
    }
}
// -- 标定 / 导入 / 导出 -------------------------------------------------------

void ReviewPage::onCalibrateRequested() {
    if (repo_ == nullptr || imageId_ <= 0) return;

    // ⚠️ 改成「先拉线、再输 mm」。Prompt §4.1 第 21 项要求的是
    //    「在图上拉一条已知长度的参考线，输入实际 mm 值，反算 mm/pixel」。
    //    只让用户敲一个数字（旧做法）等于让他自己心算 —— 而 mm/pixel
    //    这个数一旦敲错，之后所有长度与面积读数都是错的，界面上却
    //    完全看不出来。
    if (!canvas_->hasImage()) {
        emit statusMessage(tr("原图尚未解码完成，无法标定"));
        return;
    }
    if (canvas_->isCalibratingSpacing()) {
        // 再点一次当作取消。用户找不到 Esc 时的退路。
        canvas_->cancelSpacingCalibration();
        emit statusMessage(tr("已取消标定"));
        return;
    }

    canvas_->beginSpacingCalibration();
    emit statusMessage(tr("请在图上沿一段已知尺寸拖出参考线（如像质计上的 100mm），"
                          "松开后输入实际毫米数。Esc 取消。"));
}

void ReviewPage::onSpacingLineDrawn(double pixelLength) {
    if (pixelLength <= 0.0 || repo_ == nullptr || imageId_ <= 0) return;

    bool accepted = false;
    // ⚠️ 默认值给「100 mm」而不是上一次的 mm/px：这条线通常量的是
    //    像质计上的 100mm 段，给个有依据的默认值比给个抽象数字好用。
    const double millimeters = QInputDialog::getDouble(
        this, tr("像素间距标定"),
        tr("刚才那条参考线代表多少毫米？\n（测得 %1 像素）").arg(pixelLength, 0, 'f', 1),
        100.0, 0.01, 10000.0, 3, &accepted);
    if (!accepted || millimeters <= 0.0) {
        emit statusMessage(tr("已取消标定"));
        return;
    }

    // 换算在更上层做：画布只报像素数，不知道这条线代表多少毫米。
    const double millimetersPerPixel = millimeters / pixelLength;
    // 上下限是**物理**边界，不是随手定的：DR 平板像素间距通常在
    // 0.05~1.5 mm/px 之间。落在这个范围外，几乎一定是用户把
    // 「这条线代表多少毫米」输错了（比如输了 100 而实际是 10）。
    if (millimetersPerPixel < 0.005 || millimetersPerPixel > 5.0) {
        QMessageBox::warning(
            this, tr("标定数值可疑"),
            tr("算出的像素间距为 %1 mm/px，超出 DR 平板的常见范围（0.005 ~ 5 mm/px）。\n\n"
               "参考线 %2 像素代表 %3 mm —— 请核对这两项是否正确。")
                .arg(millimetersPerPixel, 0, 'f', 6)
                .arg(pixelLength, 0, 'f', 1)
                .arg(millimeters, 0, 'f', 3));
        emit statusMessage(tr("标定已放弃（数值超出合理范围）"));
        return;
    }

    int updated = 0;
    try {
        // calibrate 会写 pixel_size_mm 并**回算该影像所有有效缺陷的 mm 尺寸**。
        updated = repo_->calibrate(imageId_, millimetersPerPixel);
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("标定失败"), QString::fromUtf8(error.what()));
        return;
    }

    record_ = repo_->getImage(imageId_);
    spacing_ = spacingFromRecord(record_);
    canvas_->setSpacing(spacing_);
    defectPanel_->setImage(record_, repo_->listDefects(imageId_, true));
    refreshOverlays();

    Logger::instance().app(
        QStringLiteral("INFO"), QString::fromLatin1(kLogger),
        QStringLiteral("标定 image=%1 参考线=%2px / %3mm → pixel_size_mm=%4 回算 %5 个缺陷")
            .arg(imageId_)
            .arg(pixelLength, 0, 'f', 1)
            .arg(millimeters, 0, 'f', 3)
            .arg(millimetersPerPixel, 0, 'f', 6)
            .arg(updated));
    emit statusMessage(tr("标定完成：参考线 %1 px = %2 mm → %3 mm/px（已回算 %4 个缺陷）")
                           .arg(pixelLength, 0, 'f', 1)
                           .arg(millimeters, 0, 'f', 3)
                           .arg(millimetersPerPixel, 0, 'f', 6)
                           .arg(updated));
}

void ReviewPage::onImportRequested() {
    if (repo_ == nullptr || imageId_ <= 0) {
        emit statusMessage(tr("请先选择一张影像"));
        return;
    }
    const QString path = QFileDialog::getOpenFileName(
        this, tr("载入评定信息"), QString(), tr("评定 JSON (*.json)"));
    if (path.isEmpty()) return;

    // ⚠️ 两条读取路径，缺一不可：
    //    1) 完整评定文档 —— 我们「另存为」写出来的文件，带评片表单与视图状态；
    //    2) labelme 最小集 —— labelme 本体或别的工具导出的文件，只有 shapes。
    //    只用 1) 会读不了外部标注；只用 2) 会丢掉自己写出去的表单。
    ReviewDocument document;
    bool asFullDocument = readReviewDocument(path, &document);

    QVector<LabelmeShape> shapes;
    if (document.shapes.isEmpty()) {
        try {
            shapes = readLabelme(path);
        } catch (const std::exception& error) {
            QMessageBox::warning(this, tr("导入失败"), QString::fromUtf8(error.what()));
            return;
        }
    }

    // 告警要**显示**出来。静默吞掉的话，用户面对「导入成功但少了 3 条」
    // 只能自己猜哪 3 条。
    if (!document.warnings.isEmpty()) {
        QMessageBox::information(
            this, tr("载入评定信息"),
            tr("文件已加载，但有以下需要注意的地方：\n\n%1")
                .arg(QStringLiteral("· ") + document.warnings.join(QStringLiteral("\n· "))));
    }

    const int total = document.shapes.isEmpty() ? shapes.size() : document.shapes.size();
    if (total == 0) {
        emit statusMessage(tr("文件里没有可导入的标注"));
        if (!asFullDocument) return;
        return;
    }

    int added = 0;
    if (!document.shapes.isEmpty()) {
        for (const ReviewShape& shape : document.shapes) {
            DefectBox box;
            box.xMin = shape.xMin;
            box.yMin = shape.yMin;
            box.xMax = shape.xMax;
            box.yMax = shape.yMax;
            if (box.xMax <= box.xMin || box.yMax <= box.yMin) continue;
            try {
                repo_->addManualDefect(imageId_,
                                       shape.label.isEmpty() ? tr("未分类") : shape.label,
                                       box, std::nullopt,
                                       shape.quality.isEmpty()
                                           ? std::optional<int>()
                                           : std::optional<int>(shape.quality.toInt()),
                                       std::optional<bool>(),
                                       tr("评定文件导入"), QString());
                ++added;
            } catch (const std::exception&) {
                // 单条失败不中断整批 —— 导入 200 条时不该因为第 7 条坏
                // 就丢掉前 6 条。
            }
        }
    } else {
        for (const LabelmeShape& shape : shapes) {
            DefectBox box;
            box.xMin = shape.xMin;
            box.yMin = shape.yMin;
            box.xMax = shape.xMax;
            box.yMax = shape.yMax;
            if (box.xMax <= box.xMin || box.yMax <= box.yMin) continue;
            try {
                repo_->addManualDefect(imageId_,
                                       shape.label.isEmpty() ? tr("未分类") : shape.label,
                                       box, std::nullopt, std::nullopt, std::nullopt,
                                       tr("labelme 导入"), QString());
                ++added;
            } catch (const std::exception&) {
            }
        }
    }
    if (added > 0) repo_->refreshDefectCount(imageId_);

    // 评片表单与视图状态：只在完整文档里有。
    if (asFullDocument) {
        importedForm_ = document.form;
        if (!document.form.standard.isEmpty()) {
            propertyPanel_->setStandard(document.form.standard);
        }
        defectPanel_->setGrade(document.form.qualityGrade);
        // 结论单选是布尔（合格 / 不合格），与 grade 是两个概念；
        // 这里只在能明确判断时同步，认不出的不动。
        if (document.form.verdict == kGradePass) {
            propertyPanel_->setQualified(true);
        } else if (!document.form.verdict.isEmpty()) {
            propertyPanel_->setQualified(false);
        }
        // ⚠️ 视图状态要还原。评审结论与「当时看到的窗宽窗位」是绑定的，
        //    载入后停在别的灰度上，回看的人会对不上结论。
        applyReviewViewState(document.view);
    }

    defectPanel_->reloadDefects();
    refreshOverlays();
    onDefectsChanged();
    emit statusMessage(tr("载入完成：新增 %1 / 共 %2 条标注").arg(added).arg(total));
}

void ReviewPage::onGradeConfirmed() {
    if (repo_ != nullptr && imageId_ > 0) record_ = repo_->getImage(imageId_);
}

void ReviewPage::onExportAs() {
    if (!requireImage(tr("另存为"))) return;

    // ⚠️ 定量与标注必须建立在**原图**上。占位图阶段（压缩预览 JPEG）
    //    就导出的话，交出去的是一张有损图，而缺陷坐标是按原图记的 ——
    //    评审方按框去量会量出别的数。宁可拒绝，也不给一张对不上的图。
    if (image_.isNull() || !canvas_->hasImage()) {
        QMessageBox::warning(this, tr("无法导出"),
                             tr("原图尚未解码完成（当前只有压缩预览图）。\n"
                                "请等状态栏提示「原图就绪」后再导出。"));
        return;
    }

    const QString baseName = QFileInfo(
                                 record_.value(QStringLiteral("file_name")).toString())
                                 .completeBaseName();
    const QString directory =
        QDir(QFileInfo(repo_->imageAbsPath(record_, false)).absolutePath()).absolutePath();

    // ⚠️ 格式**由用户在过滤器里选的格式直接推断**，不再追问「要不要 16bit」。
    //    多一个对话框就多一次犹豫；TIFF 的 16bit 由 format 自动决定。
    const QString filter = tr("PNG 图片 (*.png);;JPEG 图片 (*.jpg);;BMP 图片 (*.bmp);;"
                              "TIFF 图片 (*.tif *.tiff)");
    const QString chosen = QFileDialog::getSaveFileName(
        this, tr("另存为图片（同时导出同名标注 JSON）"),
        QDir(directory).filePath(baseName + QStringLiteral(".png")), filter);
    if (chosen.trimmed().isEmpty()) return;

    dr::io::ExportOptions options;
    if (!dr::io::exportFormatFromExtension(QFileInfo(chosen).suffix(), &options.format)) {
        QMessageBox::warning(this, tr("无法导出"),
                             tr("无法从文件名判断导出格式：%1\n\n"
                                "请用扩展名指定，如 a.png / a.jpg / a.tif。")
                                 .arg(QFileInfo(chosen).fileName()));
        return;
    }
    // ⚠️ 只有 TIFF 走 16bit 归档路径。PNG/JPEG/BMP 硬写 16bit 会被
    //    QImageWriter 静默降成 8bit —— 用户以为存了原图，实际拿到的是
    //    过了 LUT 的显示图，而黑度已经算不回来了。
    options.bitDepth16 = options.format == dr::io::ExportFormat::kTiff;
    options.burnOverlays = true;

    QVector<QVariantMap> defects;
    try {
        defects = repo_->listDefects(imageId_, false);
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("无法导出"), QString::fromUtf8(error.what()));
        return;
    }

    const QImage rendered = options.bitDepth16
                                ? dr::io::renderGray16(image_)
                                : dr::io::renderDisplayImage(
                                      image_, canvas_->lut(),
                                      defectPanel_->toOverlays(&spacing_),
                                      options.burnOverlays, defectPanel_->selectedIndex());

    // ⚠️ 图片与 JSON 一起写，且 JSON 走的是**完整评定文档**（含评片表单 /
    //    视图状态 / 像素间距），不再是只带 shapes 的 labelme 最小集。
    //    图片写失败时不写 JSON —— 反过来会产生「有 JSON 没图」。
    const ReviewDocument document = buildReviewDocument();
    const dr::io::ExportResult result = dr::io::exportImageAndJson(
        chosen, options, rendered,
        // ⚠️ 必须写全限定名。成员函数名与自由函数同名（都叫
        //    buildReviewDocument），不限定的调用会解析到成员上，
        //    报「参数不匹配」。
        QString::fromUtf8(
            QJsonDocument(::weld::buildReviewDocument(document)).toJson(QJsonDocument::Indented)));
    if (!result.ok) {
        QMessageBox::warning(this, tr("导出失败"), result.error);
        return;
    }

    emit statusMessage(tr("已导出 %1 条缺陷：%2（%3 KB）＋ %4")
                           .arg(defects.size())
                           .arg(QFileInfo(result.imagePath).fileName())
                           .arg(result.imageBytes / 1024)
                           .arg(QFileInfo(result.jsonPath).fileName()));
}

ReviewDocument ReviewPage::buildReviewDocument() const {
    ReviewDocument document;
    document.imagePath = record_.value(QStringLiteral("file_name")).toString();
    // ⚠️ 用 DB 的尺寸（width/height），不是画布当前尺寸 ——
    //    用户可能翻转 / 缩放过一遍，但标注坐标仍是原始图像坐标。
    document.width = record_.value(QStringLiteral("width")).toInt();
    document.height = record_.value(QStringLiteral("height")).toInt();
    document.bitDepth = 16;  ///< RawDecoder 出来的一律是 16bit 原始灰度

    // -- 像素间距 ----------------------------------------------------------
    document.spacing.x = spacing_.xMillimeters();
    document.spacing.y = spacing_.yMillimeters();
    document.spacing.unit = spacing_.unit().isEmpty() ? QStringLiteral("mm") : spacing_.unit();
    document.spacing.calibrated = spacing_.isCalibrated();

    // -- 评片表单 ----------------------------------------------------------
    // 来源是属性面板「评片信息」页签 + 数据库里的评定结论。
    document.form = importedForm_;  ///< 先铺载入时带进来的字段，再被库里有的覆盖
    if (!propertyPanel_->standard().isEmpty()) {
        document.form.standard = propertyPanel_->standard();
    }
    // ⚠️ 写进 JSON 的必须是**稳定值**，不是译文。否则同一张片子用中文界面
    //    导出写「合格」、用英文界面导出写 "Pass"，两份档案没法比。
    document.form.verdict = defectPanel_->grade();
    document.form.qualityGrade = defectPanel_->grade();
    if (!record_.value(QStringLiteral("remark")).toString().isEmpty()) {
        document.form.remark = record_.value(QStringLiteral("remark")).toString();
    }

    // -- 视图状态 ----------------------------------------------------------
    // ⚠️ 视图状态必须存。评审结论与「当时看到的窗宽窗位」是绑定的 ——
    //    只留一堆框，三个月后回看根本不知道当时在什么灰度下判的。
    if (canvas_ != nullptr) {
        document.view.zoom = canvas_->zoom();
        document.view.windowWidth = canvas_->windowWidth();
        document.view.windowLevel = canvas_->windowLevel();
        document.view.rotation = canvas_->quarterTurns();
        document.view.hFlip = canvas_->isMirroredHorizontally();
        document.view.vFlip = canvas_->isMirroredVertically();
        document.view.inverted = canvas_->isInverted();
    }

    // -- 标注 --------------------------------------------------------------
    // ⚠️ 取的是 **overlay**（数据层坐标），不是数据库行。overlay 已经由
    //    toOverlays() 做过「视图 → 数据层」的反算，正是要写进 JSON 的那套
    //    坐标；再从行里取一遍就得再反算一次，两处公式只要有一处不同步，
    //    导出就会整体错位。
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

        // overlay 不带 result_id / flags，从对应的库里取。
        if (index < rows.size()) {
            const QVariantMap& row = rows.at(index);
            shape.id = int(defectId(row));
            // ⚠️ flags 原样保留。AI 路径塞了 confidence / severity_level /
            //    source / comment，丢一次，人工复核看到的置信度就再也
            //    回不来了。
            shape.flags = row;
            const std::optional<int> level = optIntField(row, "severity_level");
            if (level.has_value()) shape.quality = QString::number(*level);
            const double lengthMm = row.value(QStringLiteral("length_mm")).toDouble();
            if (lengthMm > 0.0) {
                shape.quantityParam = tr("长度");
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

    // ⚠️ 顺序要紧：先做**离散**的几何变换（旋转 / 镜像 / 反相），
    //    最后才是连续的缩放与窗宽窗位。反过来先设缩放的话，rotateQuarter()
    //    内部会调 fitToView() 把刚设好的缩放冲掉。
    //
    // 旋转：rotateQuarter 接受的是**增量**，而文档里存的是累计值。
    const int current = canvas_->quarterTurns();
    const int delta = ((view.rotation - current) % 4 + 4) % 4;
    if (delta != 0) canvas_->rotateQuarter(delta);

    if (canvas_->isMirroredHorizontally() != view.hFlip) canvas_->mirrorHorizontal();
    if (canvas_->isMirroredVertically() != view.vFlip) canvas_->mirrorVertical();
    canvas_->setInverted(view.inverted);

    if (view.windowWidth > 0) canvas_->setWindowLevel(view.windowWidth, view.windowLevel);
    if (view.zoom > 0.0) canvas_->setZoom(view.zoom);

    // 几何变换后叠加框要重刷 —— 画布已经按新变换映射过了，
    // 但表格里的 mm 尺寸与选中态还没跟上。
    defectPanel_->setViewTransform(canvas_->quarterTurns(),
                                   canvas_->isMirroredHorizontally(),
                                   canvas_->isMirroredVertically());
    refreshOverlays();
    propertyPanel_->setWindowLevel(canvas_->windowWidth(), canvas_->windowLevel());
}

void ReviewPage::onChangelogRequested() {
    if (repo_ == nullptr || imageId_ <= 0) return;
    const QVector<QVariantMap> entries = repo_->listImageChangelog(imageId_);
    if (entries.isEmpty()) {
        QMessageBox::information(this, tr("变更历史"),
                                 tr("该影像还没有任何变更记录。"));
        return;
    }
    QString text;
    for (const QVariantMap& entry : entries) {
        text += QStringLiteral("%1　%2　%3\n")
                    .arg(entry.value(QStringLiteral("changed_at")).toString(),
                         entry.value(QStringLiteral("action")).toString(),
                         entry.value(QStringLiteral("operator")).toString());
    }
    QMessageBox::information(this, tr("变更历史"), text);
}

// -- Tag 查看器 ---------------------------------------------------------------

void ReviewPage::onShowTags() {
    if (!requireImage(tr("DICOM Tag 信息"))) return;

    dr::TagViewerDialog dialog(this);
    // ⚠️ 摘要里的「间距」要区分「读到 DICOM Tag」与「人工标定」——
    //    两者来源不同、可信度也不同，混在一起会让人以为 DICOM 里就有。
    QString summary = tr("文件：%1\n尺寸：%2 × %3 px　位深：16 bit\n像素间距：%4")
                          .arg(QFileInfo(record_.value(QStringLiteral("file_name"))
                                             .toString())
                               .fileName())
                          .arg(image_.width())
                          .arg(image_.height())
                          .arg(spacing_.isCalibrated()
                                   ? tr("%1（%2）")
                                         .arg(spacing_.toDisplayString(),
                                              pixelSpacingSourceName(spacing_.source()))
                                   : tr("未标定"));

    dialog.setTags(image_.meta(), summary);
    connect(&dialog, &dr::TagViewerDialog::statusMessage, this, &ReviewPage::statusMessage);
    dialog.exec();
}
}  // namespace weld