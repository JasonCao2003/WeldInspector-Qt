#include "ui/main_window.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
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

#include "app/config.h"
#include "app/logging.h"
#include "app/ui_settings.h"
#include "ui/pages/detection_page.h"

#include "ui/pages/history_page.h"
#include "ui/pages/logs_page.h"
#include "ui/pages/review_page.h"
#include "ui/pages/settings_page.h"
#include "ui/shortcut_manager.h"

#include "dr/ui/Theme.h"
#include "dr/ui/ImageCanvas.h"

namespace weld {
namespace {

constexpr const char* kLogger = "weldinspector.ui.main_window";

struct NavEntry {
    int page;
    const char* title;
    const char* tip;
};

constexpr NavEntry kNavEntries[] = {
    {kPageDetection, "智能评片", "从导入图片到缺陷判定的完整流程"},
    {kPageReview, "人工复核", "核对 AI 检测结果：窗宽窗位 + 缺陷标注 + 评片记录"},
    {kPageHistory, "历史任务", "过往检测记录与结果回溯"},
};
constexpr int kNavCount = int(sizeof(kNavEntries) / sizeof(kNavEntries[0]));

}

MainWindow::MainWindow(const AppPaths& paths, Database& db, Repository& repo,
                       QWidget* parent)
    : QMainWindow(parent), paths_(paths), db_(&db), repo_(&repo) {
    setWindowTitle(QStringLiteral("%1 v%2")
                       .arg(kAppName, QString::fromLatin1(kAppVersion)));
    resize(1560, 960);

    if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance())) {
        dr::Theme::apply(*app, UiSettings::darkTheme());
    }

    buildUi();
    setupActions();
    setupStatusBar();
    setupShortcuts();

    nav_->setCurrentRow(kPageDetection);

    loadDetectorFromSettings();
}

MainWindow::~MainWindow() = default;

// ❗ 创建智能评片、人工复核等页面，并将共享的数据库和 Repository 交给页面。
void MainWindow::buildUi() {
    nav_ = new QListWidget(this);
    nav_->setFixedWidth(168);
    for (int i = 0; i < kNavCount; ++i) {
        const QString title = QString::fromUtf8(kNavEntries[i].title);
        auto* item = new QListWidgetItem(title, nav_);
        item->setToolTip(QString::fromUtf8(kNavEntries[i].tip));
    }

    stack_ = new QStackedWidget(this);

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

    connect(settingsPage_, &SettingsPage::zoomStepChanged, this, [this](int percent) {
        if (reviewPage_ != nullptr) reviewPage_->setZoomStepPercent(percent);
    });

    connect(nav_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0 || row >= kNavCount) return;
        const int page = kNavEntries[row].page;
        if (stack_ != nullptr) stack_->setCurrentIndex(page);
        onPageChanged(page);
    });

    auto* container = new QWidget(this);
    auto* layout = new QHBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(nav_);
    layout->addWidget(stack_, 1);
    setCentralWidget(container);
}

void MainWindow::setupActions() {
    QAction* settingsAction = new QAction(QStringLiteral("设置(&S)"), this);
    settingsAction->setObjectName(QStringLiteral("OpenSettings"));
    settingsAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+,")));
    connect(settingsAction, &QAction::triggered, this, &MainWindow::openSettings);
    menuBar()->addAction(settingsAction);

    QAction* logsPageAction = new QAction(QStringLiteral("日志(&L)"), this);
    logsPageAction->setObjectName(QStringLiteral("OpenLogsPage"));
    logsPageAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+L")));
    connect(logsPageAction, &QAction::triggered, this, &MainWindow::openLogs);
    menuBar()->addAction(logsPageAction);

    QAction* aboutAction = new QAction(QStringLiteral("关于(&A)"), this);
    aboutAction->setObjectName(QStringLiteral("About"));
    connect(aboutAction, &QAction::triggered, this, &MainWindow::showAbout);
    menuBar()->addAction(aboutAction);
}

void MainWindow::setupShortcuts() {
    shortcuts_ = new ShortcutManager(this);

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

    for (QAction* action : findChildren<QAction*>()) {
        if (action->isSeparator() || action->menu() != nullptr) continue;
        shortcuts_->registerAction(action);
    }

    shortcuts_->load();
}

void MainWindow::setupStatusBar() {
    statusModel_ = new QLabel(this);
    statusModel_->setToolTip(QStringLiteral("当前模型"));
    statusConf_ = new QLabel(this);
    statusConf_->setToolTip(QStringLiteral("默认置信度阈值"));

    statusWindowLevel_ = new QLabel(this);
    statusWindowLevel_->setToolTip(QStringLiteral("窗宽窗位与缩放"));
    statusWindowLevel_->setMinimumWidth(160);
    statusWindowLevel_->setAlignment(Qt::AlignCenter);
    statusWindowLevel_->setText(QStringLiteral("W:0 L:0 S:1.00"));

    statusBar()->addPermanentWidget(statusModel_);
    statusBar()->addPermanentWidget(statusWindowLevel_);
    statusBar()->addPermanentWidget(statusConf_);
    statusBar()->showMessage(QStringLiteral("就绪"));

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
    if (row >= 0) nav_->setCurrentRow(row);
}

void MainWindow::openSettings() {
    if (stack_ == nullptr) return;
    stack_->setCurrentIndex(kPageSettings);
    {
        const QSignalBlocker blocker(nav_);
        nav_->setCurrentRow(-1);
    }
    onPageChanged(kPageSettings);
}

void MainWindow::openLogs() {
    if (stack_ == nullptr) return;
    stack_->setCurrentIndex(kPageLogs);
    {
        const QSignalBlocker blocker(nav_);
        nav_->setCurrentRow(-1);
    }
    onPageChanged(kPageLogs);
}

// ❗ 把当前影像的 image_id 交给 ReviewPage，再切换到人工复核页。
void MainWindow::gotoReviewImage(qint64 imageId) {
    reviewImageRequested_ = true;
    if (reviewPage_ != nullptr) reviewPage_->loadImage(imageId);
    gotoPage(kPageReview);
}

void MainWindow::refreshToolbarIcons() {
    if (reviewPage_ != nullptr) reviewPage_->refreshToolbarIcons();
}

void MainWindow::onPageChanged(int index) {
    if (lastPageIndex_ == kPageReview && index != kPageReview && !revertingPage_ &&
        reviewPage_ != nullptr && reviewPage_->hasPendingChanges()) {
        if (!reviewPage_->resolvePendingChanges(
                QStringLiteral("切换页面"))) {
            revertingPage_ = true;
            const int back = navRowFor(kPageReview);
            if (back >= 0) nav_->setCurrentRow(back);
            else stack_->setCurrentIndex(kPageReview);
            revertingPage_ = false;
            return;
        }
    }
    if (!revertingPage_) lastPageIndex_ = index;

    if (revertingPage_) return;

    if (index == kPageHistory) {
        if (historyPage_ != nullptr) historyPage_->refresh();
    } else if (index == kPageReview) {
        if (reviewPage_ != nullptr) {
            const bool jumpedWithImage = reviewImageRequested_;
            reviewImageRequested_ = false;
            reviewPage_->onEntered(jumpedWithImage);
        }
    } else if (index == kPageSettings) {
        if (settingsPage_ != nullptr) settingsPage_->reload();
    }
}


// ❗ 按数据库中的模型路径或模型目录找到 ONNX，加载检测器并同步检测页默认阈值。
void MainWindow::loadDetectorFromSettings() {
    const QString configured =
        db_->getSetting(QString::fromLatin1(kKeyOnnxPath), QString()).toString();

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

    const double threshold = detector_->imageThreshold();
    detectionPage_->setDefaultThreshold(threshold);

    const QString fileName = QFileInfo(onnxPath).fileName();
    const QString message = QStringLiteral("模型已加载：%1（默认阈值 %2）")
                                .arg(fileName, QString::number(threshold, 'f', 6));
    statusBar()->showMessage(message);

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
                                  .arg(threshold, 0, 'f', 6));
    }
}

void MainWindow::adoptModel(const QString& onnxPath) {
    if (onnxPath.isEmpty()) return;
    const QString fileName = QFileInfo(onnxPath).fileName();

    try {
        for (const QVariantMap& model : repo_->listModels()) {
            if (model.value(QStringLiteral("onnx_path")).toString() == fileName) {
                return;
            }
        }

        const QStringList names =
            detector_ != nullptr ? detector_->classNames() : QStringList();
        const qint64 modelId = repo_->registerModel(
            QFileInfo(onnxPath).completeBaseName(), QStringLiteral("1.0.0"), fileName,
            names, QString(), detector_->imageThreshold(), 0.45, 0.001, 100, std::nullopt, true);
        repo_->setActiveModel(modelId);
        db_->setSetting(QString::fromLatin1(kKeyOnnxPath), fileName);
        Logger::instance().app(QStringLiteral("INFO"), QString::fromLatin1(kLogger),
                               QStringLiteral("自动登记 models/ 下的模型 %1（%2 个类别）")
                                   .arg(fileName)
                                   .arg(names.size()));
    } catch (const std::exception& error) {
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

    const QStringList names = loaded->classNames();

    try {
        repo_->syncDefectClasses(names);
    } catch (const std::exception& error) {
        Logger::instance().app(
            QStringLiteral("WARNING"), QString::fromLatin1(kLogger),
            QStringLiteral("同步模型类别失败（不影响推理）：%1")
                .arg(QString::fromUtf8(error.what())));
    }

    detector_ = std::move(loaded);
    detectionPage_->setDefaultThreshold(detector_->imageThreshold());
    detectionPage_->setModelReady(true, detector_->modelDescription());

    const double elapsed = nowMs() - started;
    Logger::instance().app(QStringLiteral("INFO"), QString::fromLatin1(kLogger),
                           QStringLiteral("模型已加载 文件=%1 类别=%2 耗时=%3ms")
                               .arg(QFileInfo(onnxPath).fileName())
                               .arg(names.size())
                               .arg(elapsed, 0, 'f', 1));

    if (message != nullptr) *message = QStringLiteral("模型已加载");
    return true;
}

void MainWindow::closeEvent(QCloseEvent* event) {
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

}
