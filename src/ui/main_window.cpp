#include "ui/main_window.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QListWidget>
#include <QMenuBar>
#include <QCoreApplication>
#include <QMessageBox>
#include <QStackedWidget>
#include <QStatusBar>
#include <QUrl>

#include "app/config.h"
#include "app/logging.h"
#include "app/ui_settings.h"
#include "ui/pages/detection_page.h"

// ===========================================================================
// 五个页面现在都已落地，人工复核 / 历史任务 / 日志 / 设置直接 include。
//
// stack 里 1~4 号位曾经放过占位页 —— **页号必须和 nav 索引对齐**，
// 否则 gotoPage(1) 会跳到不存在的 widget 上，各处 gotoPage 的行为都会错位。
// 占位逻辑已随真实页面一并删除。
// ===========================================================================
#include "ui/pages/history_page.h"
#include "ui/pages/logs_page.h"
#include "ui/pages/review_page.h"
#include "ui/pages/settings_page.h"
#include "ui/shortcut_manager.h"

// DR 评片子系统：深色主题 + 人工复核的控件（画布 / 属性面板 / 工具栏）。
#include "dr/ui/Theme.h"
#include "dr/ui/ImageCanvas.h"

namespace weld {
namespace {

/// 与 Python 版 `logs.get_logger("weldinspector.ui.main_window")` 对应。
constexpr const char* kLogger = "weldinspector.ui.main_window";

/// 导航项：(页号, 显示名, 悬浮提示)。**顺序即左侧列表顺序**。
///
/// ⚠️ 页号显式写出来，不再假设「行号 == 页号」——「设置」页不在左侧导航里
///    （它挪到了顶部菜单栏），所以导航行数与 kPageCount 不再相等。
struct NavEntry {
    int page;
    const char* title;
    const char* tip;
};

// ⚠️「设置」与「日志」都不在左侧导航里（挪到了顶部菜单栏 / 帮助菜单），
//    所以导航行数与 kPageCount 不相等。
constexpr NavEntry kNavEntries[] = {
    {kPageDetection, "智能评片", "从导入图片到缺陷判定的完整流程"},
    {kPageReview, "人工复核", "核对 AI 检测结果：窗宽窗位 + 缺陷标注 + 评片记录"},
    {kPageHistory, "历史任务", "过往检测记录与结果回溯"},
};
constexpr int kNavCount = int(sizeof(kNavEntries) / sizeof(kNavEntries[0]));

}  // namespace

MainWindow::MainWindow(const AppPaths& paths, Database& db, Repository& repo,
                       QWidget* parent)
    : QMainWindow(parent), paths_(paths), db_(&db), repo_(&repo) {
    setWindowTitle(QStringLiteral("%1 v%2")
                       .arg(kAppName, QString::fromLatin1(kAppVersion)));
    // 1560×960 是为 1560 宽的三栏布局留的：左导航 168 + 文件栏 300 +
    // 属性栏 320 = 788 固定，中间画布剩 ~770。再窄画布就放不下 4096px 图了。
    resize(1560, 960);

    // ⚠️ 主题必须在**建任何控件之前**装上：QPalette 是构造期快照，
    //    后建的控件仍会读全局调色板，但已经建好的不会回溯重绘。
    //    DR 子系统依赖它（Prompt §七：暗环境读片）。
    // ⚠️ 判空不是多余的：MainWindow 也被单测/工具代码以 QWidget 方式构造，
    //    那时若没有 QApplication（只建了 QCoreApplication），
    //    qobject_cast 会返回 nullptr，解引用即崩。
    if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance())) {
        // 深 / 浅由「设置」页持久化（UiSettings，默认深色）。
        dr::Theme::apply(*app, UiSettings::darkTheme());
    }

    buildUi();
    setupActions();
    setupStatusBar();
    // ⚠️ 必须在 buildUi()（建出各页面与工具栏）与 setupActions()（建出菜单）
    //    之后调 —— 它要收集这两处的动作并套用用户改过的快捷键。
    setupShortcuts();

    // 先落到 0 号页再加载模型：setCurrentRow 会触发 onPageChanged(0)，
    // 那时页面都已就位。
    nav_->setCurrentRow(kPageDetection);

    // ⚠️ 放最后：加载模型要往 detectionPage 上推「模型就绪」与默认阈值，
    //    页面没建好就调会是空指针。
    loadDetectorFromSettings();
}

MainWindow::~MainWindow() = default;

void MainWindow::buildUi() {
    nav_ = new QListWidget(this);
    nav_->setFixedWidth(168);
    for (int i = 0; i < kNavCount; ++i) {
        const QString title = QString::fromUtf8(kNavEntries[i].title);
        auto* item = new QListWidgetItem(title, nav_);
        item->setToolTip(QString::fromUtf8(kNavEntries[i].tip));
        // ⚠️ 不要把 title 存进 UserRole 当 id 用：title 会随文案改动而变。
        //    页面切换按页号走（gotoPage / onPageChanged），不需要字符串键。
    }

    stack_ = new QStackedWidget(this);

    // 页面按 PageIndex 构造（与 PageIndex 严格对应）。
    detectionPage_ = new DetectionPage(this);
    stack_->addWidget(detectionPage_);

reviewPage_ = new ReviewPage(this);
    historyPage_ = new HistoryPage(this);
    logsPage_ = new LogsPage(this);
    settingsPage_ = new SettingsPage(this);
    stack_->addWidget(reviewPage_);
    stack_->addWidget(historyPage_);
    stack_->addWidget(logsPage_);
    stack_->addWidget(settingsPage_);

    connect(reviewPage_, &ReviewPage::statusMessage, this,
            [this](const QString& text) { statusBar()->showMessage(text, 4000); });

    // 「设置 → 界面 → 缩放步长」实时套到人工复核的画布上。
    connect(settingsPage_, &SettingsPage::zoomStepChanged, this, [this](int percent) {
        if (reviewPage_ != nullptr) reviewPage_->setZoomStepPercent(percent);
    });

    // 导航行 → 页号（不再假设「行号 == 页号」）。
    connect(nav_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0 || row >= kNavCount) return;
        const int page = kNavEntries[row].page;
        if (stack_ != nullptr) stack_->setCurrentIndex(page);
        onPageChanged(page);
    });

    // 零边距零间距：左侧导航与页面区贴死，看起来是一整块而不是两个控件。
    auto* container = new QWidget(this);
    auto* layout = new QHBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(nav_);
    layout->addWidget(stack_, 1);
    setCentralWidget(container);
}

void MainWindow::setupActions() {
    QMenu* fileMenu = menuBar()->addMenu(QStringLiteral("文件(&F)"));

    QAction* importAction = new QAction(QStringLiteral("导入图片(&I)..."), this);
    // 稳定 id：快捷键设置按它存 QSettings。见 ToolBarBuilder::addAction 的注释。
    importAction->setObjectName(QStringLiteral("ImportImages"));
    importAction->setShortcut(QKeySequence(QKeySequence::StandardKey::Open));
    connect(importAction, &QAction::triggered, this, &MainWindow::importImages);
    fileMenu->addAction(importAction);

    // ⚠️ 文案必须是**它实际做的事**。这一项以前叫「导出当前标注为 labelme
    //    JSON」，现在走的是人工复核的「另存为」（图片 + JSON）。
    //    名字不改的话，用户在菜单里点「导出 labelme JSON」，拿到的是
    //    一张 PNG + 一份 JSON —— 而他会以为自己只导出了标注。
    QAction* exportAction =
        new QAction(QStringLiteral("另存为图片 + 标注 JSON(&E)..."), this);
    exportAction->setObjectName(QStringLiteral("SaveAsImage"));
    exportAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+E")));
    connect(exportAction, &QAction::triggered, this, &MainWindow::saveAs);
    fileMenu->addAction(exportAction);

    fileMenu->addSeparator();

    QAction* quitAction = new QAction(QStringLiteral("退出(&Q)"), this);
    quitAction->setObjectName(QStringLiteral("Quit"));
    quitAction->setShortcut(QKeySequence(QKeySequence::StandardKey::Quit));
    connect(quitAction, &QAction::triggered, this, &MainWindow::close);
    fileMenu->addAction(quitAction);

    // 「设置」放到顶部菜单栏，和「文件 / 帮助」并排（左侧导航不再有这一项）。
    // 直接 addAction 到菜单栏 → 表现为一个可点击的按钮，而不是一个菜单。
    QAction* settingsAction =
        new QAction(QStringLiteral("设置(&S)"), this);
    settingsAction->setObjectName(QStringLiteral("OpenSettings"));
    settingsAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+,")));
    connect(settingsAction, &QAction::triggered, this, &MainWindow::openSettings);
    menuBar()->addAction(settingsAction);

    QMenu* helpMenu = menuBar()->addMenu(QStringLiteral("帮助(&H)"));

    // 「日志」页从左侧导航移到帮助菜单（行为与「设置」一致：页面还在，
    // 只是入口位置变了）。
    QAction* logsPageAction =
        new QAction(QStringLiteral("日志(&L)"), this);
    logsPageAction->setObjectName(QStringLiteral("OpenLogsPage"));
    logsPageAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+L")));
    connect(logsPageAction, &QAction::triggered, this, &MainWindow::openLogs);
    helpMenu->addAction(logsPageAction);

    // ⚠️ 助记符改用 D：与「日志(&L)」在同一菜单里，两个 L 会撞。
    QAction* logsDirAction =
        new QAction(QStringLiteral("打开日志目录(&D)"), this);
    logsDirAction->setObjectName(QStringLiteral("OpenLogs"));
    connect(logsDirAction, &QAction::triggered, this, &MainWindow::openLogsDirectory);
    helpMenu->addAction(logsDirAction);

    helpMenu->addSeparator();

    QAction* aboutAction = new QAction(QStringLiteral("关于(&A)"), this);
    aboutAction->setObjectName(QStringLiteral("About"));
    connect(aboutAction, &QAction::triggered, this, &MainWindow::showAbout);
    helpMenu->addAction(aboutAction);
}

void MainWindow::setupShortcuts() {
    // ⚠️ 必须在这里（构造期最后）收集，而不是更早：工具栏动作由
    //    ReviewPage 在自己的构造函数里建，页面没建好时它们是空的 ——
    //    那时注册表里一条记录都没有，设置页会显示成一张空表。
    shortcuts_ = new ShortcutManager(this);

    // 人工复核的工具栏动作。objectName 在 ToolBarBuilder 里设好。
    if (reviewPage_ != nullptr) {
        const dr::ToolBarBuilder::Actions& actions = reviewPage_->actions();
        for (QAction* action : {actions.view.fitInView,   actions.view.reset,
                                actions.view.increaseContrast, actions.view.decreaseContrast,
                                actions.view.invert,      actions.view.mirrorHorizontal,
                                actions.view.rotateCcw,   actions.view.rotateCw,
                                actions.view.dicomTagInfo, actions.view.saveAs,
                                actions.tool.pan,         actions.tool.reviewBox,
                                actions.tool.ruler}) {
            shortcuts_->registerAction(action);
        }
    }

    // 菜单动作。
    if (menuBar() != nullptr) {
        for (QAction* action : menuBar()->findChildren<QAction*>()) {
            // 分隔符与子菜单标题不算动作。
            if (action->isSeparator() || action->menu() != nullptr) continue;
            shortcuts_->registerAction(action);
        }
    }

    // 先把出厂默认定下来，再让用户覆盖盖上去 —— 顺序反了的话
    // 「恢复默认」会恢复成用户改过的值。
    shortcuts_->load();
}

void MainWindow::setupStatusBar() {
    statusModel_ = new QLabel(this);
    statusModel_->setToolTip(QStringLiteral("当前模型"));
    statusConf_ = new QLabel(this);
    statusConf_->setToolTip(QStringLiteral("默认置信度阈值"));

    // Prompt §3.5：状态栏中段是「W:xx L:xx S:x.xx」。
    // 它是 permanent widget —— 瞬时消息（showMessage）会顶掉左侧普通项，
    // 但 permanent 项永远在最右侧可见，所以切到别的页时读数不会消失。
    statusWindowLevel_ = new QLabel(this);
    statusWindowLevel_->setToolTip(QStringLiteral("窗宽窗位与缩放"));
    statusWindowLevel_->setMinimumWidth(160);
    statusWindowLevel_->setAlignment(Qt::AlignCenter);
    statusWindowLevel_->setText(QStringLiteral("W:0 L:0 S:1.00"));

    statusBar()->addPermanentWidget(statusModel_);
    statusBar()->addPermanentWidget(statusWindowLevel_);
    statusBar()->addPermanentWidget(statusConf_);
    statusBar()->showMessage(QStringLiteral("就绪"));

    // ⚠️ 右栏「图片工具」页签已移除，W/L 与缩放读数改由状态栏承载。
    //    画布发 viewStateChanged，这里只更新那个 permanent widget ——
    //    瞬时消息（showMessage）顶不掉它。
    if (reviewPage_ != nullptr && reviewPage_->canvas() != nullptr) {
        connect(reviewPage_->canvas(), &dr::ImageCanvas::viewStateChanged, this,
                [this](double zoom, int windowWidth, int windowLevel) {
                    if (statusWindowLevel_ == nullptr) return;
                    statusWindowLevel_->setText(QStringLiteral("W:%1 L:%2 S:%3")
                                                    .arg(windowWidth)
                                                    .arg(windowLevel)
                                                    .arg(zoom, 0, 'f', 2));
                });
    }

    connect(this, &MainWindow::uiStatusMessage, this,
            [this](const QString& text) { statusBar()->showMessage(text, 4000); });
}

void MainWindow::showAbout() {
    QMessageBox::about(
        this, QStringLiteral("关于"),
        QStringLiteral("<b>%1</b> v%2<br><br>"
              "单机版焊缝智能评片与人工复核工具。<br>"
              "推理使用 ONNX Runtime，标注兼容 labelme 格式。")
            .arg(kAppName, QString::fromLatin1(kAppVersion)));
}

void MainWindow::importImages() {
    // 菜单「导入图片」等价于「切到智能评片页并打开导入对话框」——
    // 直接复用页面的入口，免得两处各写一份打开逻辑。
    gotoPage(kPageDetection);
    detectionPage_->openImportDialog();
}

int MainWindow::currentPageIndex() const {
    return stack_ != nullptr ? stack_->currentIndex() : -1;
}

int MainWindow::navRowFor(int page) const {
    for (int row = 0; row < kNavCount; ++row) {
        if (kNavEntries[row].page == page) return row;
    }
    return -1;
}

void MainWindow::gotoPage(int index) {
    if (index < 0 || index >= kPageCount) return;
    if (index == kPageSettings) {
        openSettings();
        return;
    }
    if (index == kPageLogs) {
        openLogs();
        return;
    }
    const int row = navRowFor(index);
    if (row >= 0) nav_->setCurrentRow(row);  // 连带触发 stack 切换与 onPageChanged
}

void MainWindow::openSettings() {
    if (stack_ == nullptr) return;
    // 左侧导航没有「设置」这一项（它在顶部菜单栏），直接切 stack 并清掉导航选中。
    stack_->setCurrentIndex(kPageSettings);
    {
        const QSignalBlocker blocker(nav_);
        nav_->setCurrentRow(-1);
    }
    onPageChanged(kPageSettings);
}

void MainWindow::openLogs() {
    if (stack_ == nullptr) return;
    // 与「设置」同理：日志页不在左侧导航里（在帮助菜单），直接切 stack。
    stack_->setCurrentIndex(kPageLogs);
    {
        const QSignalBlocker blocker(nav_);
        nav_->setCurrentRow(-1);
    }
    onPageChanged(kPageLogs);
}

void MainWindow::gotoReviewImage(qint64 imageId) {
    // ⚠️ 标志必须在 gotoPage 之**前**置位：gotoPage 会同步触发
    //    onPageChanged(kPageReview)，那里就把标志读走并复位了。
    //    顺序反了的话每次跳转都会被当成「直接打开」，进来就是空白。
    reviewImageRequested_ = true;
    if (reviewPage_ != nullptr) reviewPage_->loadImage(imageId);
    gotoPage(kPageReview);
}

void MainWindow::refreshToolbarIcons() {
    if (reviewPage_ != nullptr) reviewPage_->refreshToolbarIcons();
}

void MainWindow::saveAs() {
    // ⚠️ **唯一**的导出入口：人工复核的「另存为」。
    //    人工复核持有全部人工修正（改过的框、改过的等级），而且它一次
    //    写出图片 + JSON。智能评片页原本还有一个「导出 labelme JSON」
    //    按钮，只导 JSON 不导图 —— 两个入口导出的东西不一样，
    //    已删除（见 DetectionPage 里的说明）。
    //
    //    没打开影像时 onExportAs() 会给出可操作的提示，这里不再做退路。
    if (reviewPage_ != nullptr) reviewPage_->exportCurrent();
}

void MainWindow::openLogsDirectory() {
    if (logsPage_ != nullptr) {
        logsPage_->openDir();
        return;
    }
    // 直接调系统文件管理器。目录不存在先建 —— 用户第一次点「打开日志目录」
    // 就该看到目录，而不是一个「路径不存在」的报错。
    const QString directory = paths_.logsDir();
    QDir().mkpath(directory);
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(directory))) {
        QMessageBox::information(this, QStringLiteral("日志目录"), directory);
    }
}

void MainWindow::onPageChanged(int index) {
    // 离开人工复核且还有未确认改动 → 提示确认/放弃；用户取消则切回复核页。
    if (lastPageIndex_ == kPageReview && index != kPageReview && !revertingPage_ &&
        reviewPage_ != nullptr && reviewPage_->hasPendingChanges()) {
        if (!reviewPage_->resolvePendingChanges(
                QStringLiteral("切换页面"))) {
            revertingPage_ = true;
            const int back = navRowFor(kPageReview);
            if (back >= 0) nav_->setCurrentRow(back);  ///< 会再触发一次本函数
            else stack_->setCurrentIndex(kPageReview);
            revertingPage_ = false;
            return;
        }
    }
    if (!revertingPage_) lastPageIndex_ = index;

    // ⚠️ 正在把导航切回复核页：这次 onPageChanged 是「撤销上一步」触发的，
    //    不能再跑页面进入逻辑（否则 onEntered(false) 会把复核上下文清空）。
    if (revertingPage_) return;

    // 切页面时刷新数据，让列表总是最新的。
    if (index == kPageHistory) {
        if (historyPage_ != nullptr) historyPage_->refresh();
    } else if (index == kPageReview) {
        if (reviewPage_ != nullptr) {
            // ⚠️ 必须区分「带着影像跳进来」与「直接点导航进来」。
            //    前者要保留刚 loadImage() 的那张，后者要清空 ——
            //    不区分的话，从检测页跳进来会立刻被清掉（因为跳转也是
            //    走 gotoPage → onPageChanged），表现为「点了复核但一片空白」。
            const bool jumpedWithImage = reviewImageRequested_;
            reviewImageRequested_ = false;
            reviewPage_->onEntered(jumpedWithImage);
        }
    } else if (index == kPageSettings) {
        if (settingsPage_ != nullptr) settingsPage_->reload();
    }
    // kPageLogs（日志）由 LogsPage 的 showEvent 自动刷新 —— 它的定时器
    // 只在本页可见时跑，切进来时自然会 reload 一次。
}

// -- 模型 --------------------------------------------------------------------

void MainWindow::loadDetectorFromSettings() {
    const QString configured =
        db_->getSetting(QString::fromLatin1(kKeyOnnxPath), QString()).toString();

    // findAnyOnnx 而不是 resolveOnnx：用户最常见的用法是「把模型从云盘
    // 下载下来、丢进 models/」，文件名未必正好叫 weld_detector.onnx。
    // resolveOnnx 只认配置里那个名字，改个名就报「没有模型」——
    // 而文件明明就在 models/ 里躺着。
    const QString onnxPath = paths_.findAnyOnnx(configured);
    if (onnxPath.isEmpty()) {
        const QString message = QStringLiteral(
            "未配置可用模型，请把 ONNX 放进 models/ 或到「设置」页导入");
        statusBar()->showMessage(message);
        detectionPage_->setModelReady(false, QStringLiteral("未配置模型"));
        Logger::instance().app(
            QStringLiteral("INFO"), QString::fromLatin1(kLogger),
            QStringLiteral("未找到模型（配置值=%1）。查找目录：%2、%3")
                .arg(configured.isEmpty() ? QStringLiteral("空") : configured,
                     paths_.modelsDir, paths_.programModelsDir));
        if (statusModel_ != nullptr) statusModel_->setText(QStringLiteral("模型：未加载"));
        if (statusConf_ != nullptr) statusConf_->clear();
        return;
    }

    QString result;
    if (!loadDetector(onnxPath, &result)) return;

    adoptModel(onnxPath);

    const double threshold =
        db_->getSetting(QString::fromLatin1(kKeyConfThreshold), 0.25).toDouble();
    detectionPage_->setDefaultThreshold(threshold);

    const QString fileName = QFileInfo(onnxPath).fileName();
    const QString message = QStringLiteral("模型已加载：%1（默认阈值 %2）")
                                .arg(fileName, QString::number(threshold, 'f', 2));
    statusBar()->showMessage(message);

    // 状态栏常驻段：模型名与默认阈值。常驻显示的好处是滚屏/新提示把
    // 瞬时消息顶掉之后，模型状态还看得见。
    const QVariantMap model = repo_->activeModel();
    const QString name = model.value(QStringLiteral("model_name")).toString();
    const QString version = model.value(QStringLiteral("version")).toString();
    if (statusModel_ != nullptr) {
        statusModel_->setText(
            name.isEmpty()
                ? QStringLiteral("模型：%1").arg(fileName)
                : QStringLiteral("模型：%1@%2")
                      .arg(name, version));
    }
    if (statusConf_ != nullptr) {
        statusConf_->setText(QStringLiteral("默认阈值：%1")
                                  .arg(threshold, 0, 'f', 2));
    }
}

void MainWindow::adoptModel(const QString& onnxPath) {
    // 把「直接丢进 models/ 的模型」登记进 model_registry 并设为当前。
    //
    // 只登记数据库里还没有的权重（按文件名比对）。用户若已在「设置」页给
    // 模型起过名字 / 填过版本，这里必须原样保留 —— 自动登记是为了让
    // 「设置」页和状态栏不打架，不是为了覆盖用户的输入。
    if (onnxPath.isEmpty()) return;
    const QString fileName = QFileInfo(onnxPath).fileName();

    try {
        for (const QVariantMap& model : repo_->listModels()) {
            if (model.value(QStringLiteral("onnx_path")).toString() == fileName) {
                return;  // 已登记：保留用户填的名称/版本，不动。
            }
        }

        const QStringList names =
            detector_ != nullptr ? detector_->classNames() : QStringList();
        const qint64 modelId = repo_->registerModel(
            QFileInfo(onnxPath).completeBaseName(), QStringLiteral("1.0.0"), fileName,
            names, QString(), 0.25, 0.45, 0.001, 100, std::nullopt, true);
        repo_->setActiveModel(modelId);
        // 存文件名而非绝对路径：换机器 / 挪目录后仍能解析到。
        db_->setSetting(QString::fromLatin1(kKeyOnnxPath), fileName);
        Logger::instance().app(QStringLiteral("INFO"), QString::fromLatin1(kLogger),
                               QStringLiteral("自动登记 models/ 下的模型 %1（%2 个类别）")
                                   .arg(fileName)
                                   .arg(names.size()));
    } catch (const std::exception& error) {
        // 登记失败不该拦住推理 —— 模型已经加载好了，用户能正常干活。
        Logger::instance().app(QStringLiteral("ERROR"), QString::fromLatin1(kLogger),
                               QStringLiteral("自动登记模型失败（不影响推理）：%1")
                                   .arg(QString::fromUtf8(error.what())));
    }
}

bool MainWindow::loadDetector(const QString& onnxPath, QString* message) {
    const double started = nowMs();

    std::unique_ptr<OnnxDetector> loaded;
    try {
        loaded = std::make_unique<OnnxDetector>(onnxPath);
    } catch (const InferError& error) {
        const QString text = QStringLiteral("模型加载失败：InferError: %1").arg(error.message());
        statusBar()->showMessage(text);
        detectionPage_->setModelReady(false, text);
        Logger::instance().app(QStringLiteral("ERROR"), QString::fromLatin1(kLogger),
                               QStringLiteral("加载模型失败 文件=%1 原因=%2")
                                   .arg(onnxPath, error.message()));
        if (message != nullptr) *message = text;
        return false;
    } catch (const std::exception& error) {
        const QString text = QStringLiteral("模型加载失败：%1")
                                 .arg(QString::fromUtf8(error.what()));
        statusBar()->showMessage(text);
        detectionPage_->setModelReady(false, text);
        Logger::instance().app(QStringLiteral("ERROR"), QString::fromLatin1(kLogger),
                               QStringLiteral("加载模型失败 文件=%1 原因=%2")
                                   .arg(onnxPath, QString::fromUtf8(error.what())));
        if (message != nullptr) *message = text;
        return false;
    }

    // 先建好新模型再换指针：构造失败时旧模型还能继续用（热切换语义）。
    const QStringList names = loaded->classNames();

    // 把模型类别同步进 defect_class，保证推理结果能按名字反查 class_id。
    // ⚠️ 这一步失败**不能**算加载失败：模型本身没问题，只是类别映射退化成
    //   按 labelId 兜底（infer.h 的 detect() 明确支持这个退化路径）。
    try {
        repo_->syncDefectClasses(names);
    } catch (const std::exception& error) {
        Logger::instance().app(
            QStringLiteral("WARNING"), QString::fromLatin1(kLogger),
            QStringLiteral("同步模型类别失败（不影响推理）：%1")
                .arg(QString::fromUtf8(error.what())));
    }

    detector_ = std::move(loaded);
    detectionPage_->setModelReady(true, QString());

    const double elapsed = nowMs() - started;
    Logger::instance().app(QStringLiteral("INFO"), QString::fromLatin1(kLogger),
                           QStringLiteral("模型已加载 文件=%1 类别=%2 耗时=%3ms")
                               .arg(QFileInfo(onnxPath).fileName())
                               .arg(names.size())
                               .arg(elapsed, 0, 'f', 1));

    // ⚠️ 走到这里就是成功。**不能**写成
    //    `ok = detectionPage->setModelReady(...)` —— 那是个 void setter、
    //    没有返回值，`ok` 会恒为 false，于是：
    //      * 启动时的「模型已加载」状态栏提示和默认阈值永远不生效；
    //      * 设置页「导入模型 / 重新加载」永远弹「失败」，哪怕模型好好的。
    if (message != nullptr) *message = QStringLiteral("模型已加载");
    return true;
}

void MainWindow::closeEvent(QCloseEvent* event) {
    // 退出前处理人工复核里未确认的暂存改动；用户取消则不退出。
    if (reviewPage_ != nullptr && reviewPage_->hasPendingChanges()) {
        if (!reviewPage_->resolvePendingChanges(
                QStringLiteral("退出程序"))) {
            event->ignore();
            return;
        }
    }
    Logger::instance().app(QStringLiteral("INFO"), QString::fromLatin1(kLogger),
                           QStringLiteral("应用退出"));
    if (db_ != nullptr) {
        try {
            db_->close();
        } catch (const std::exception& error) {
            Logger::instance().app(QStringLiteral("ERROR"), QString::fromLatin1(kLogger),
                                   QStringLiteral("关闭数据库失败：%1")
                                       .arg(QString::fromUtf8(error.what())));
        }
    }
    QMainWindow::closeEvent(event);
}

}  // namespace weld
