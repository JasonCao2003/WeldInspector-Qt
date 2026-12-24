#pragma once

#include <QMainWindow>
#include <QString>

#include <memory>

#include "app/paths.h"
#include "core/infer.h"
#include "db/database.h"
#include "db/repository.h"

class QCloseEvent;
class QLabel;
class QListWidget;
class QStackedWidget;

namespace weld {

class ShortcutManager;

class DetectionPage;

class ReviewPage;
class HistoryPage;
class LogsPage;
class SettingsPage;

enum PageIndex {
    kPageDetection = 0,
    kPageReview = 1,
    kPageHistory = 2,
    kPageLogs = 3,
    kPageSettings = 4,
    kPageCount = 5,
};

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    MainWindow(const AppPaths& paths, Database& db, Repository& repo,
               QWidget* parent = nullptr);
    ~MainWindow() override;

    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;


    AppPaths& paths() { return paths_; }
    Database& db() { return *db_; }
    Repository& repo() { return *repo_; }

    // 当前模型；未加载时返回 nullptr（页面自己判空）
    OnnxDetector* detector() { return detector_.get(); }
    bool isModelReady() const { return detector_ != nullptr; }

    DetectionPage* detectionPage() const { return detectionPage_; }

    // 人工复核页
    ReviewPage* reviewPage() const { return reviewPage_; }

    // 切主题后重画工具栏图标（图标颜色是构建期烘进 QPixmap 的）
    void refreshToolbarIcons();

    // 当前所在页的下标（对应 kPage* 常量）
    int currentPageIndex() const;

    // 快捷键注册表（设置页的自定义界面要用它）
    ShortcutManager* shortcuts() const { return shortcuts_; }

    // 切到第 index 页（会自动触发该页的刷新钩子）
    void gotoPage(int index);

    // 跳到「人工复核」页并载入指定影像
    void gotoReviewImage(qint64 imageId);

    // 加载（或热切换）ONNX 模型
    bool loadDetector(const QString& onnxPath, QString* message = nullptr);

protected:
    void closeEvent(QCloseEvent* event) override;

signals:
    // 给状态栏的一句话提示（DR 子系统等子页面用它汇报进度）
    void uiStatusMessage(const QString& text);

private slots:
    // 导航切页
    void onPageChanged(int index);

    // 打开「设置」页（顶部菜单栏入口；左侧导航没有这一项）
    void openSettings();

    // 打开「日志」页（帮助菜单入口；左侧导航没有这一项）
    void openLogs();

    void showAbout();

private:
    // 某一页在左侧导航里的行号；不在导航里（设置 / 日志）返回 -1
    int navRowFor(int page) const;
    // 收集工具栏 + 菜单的动作、从 QSettings 套用用户改过的快捷键
    void setupShortcuts();
    void buildUi();
    void setupActions();
    void setupStatusBar();

    // 启动时按 app_setting 里记的 onnx_path 找模型并加载
    void loadDetectorFromSettings();
    // 把「直接丢进 models/ 的模型」登记进 model_registry 并设为当前
    void adoptModel(const QString& onnxPath);

    AppPaths paths_;
    Database* db_ = nullptr;
    Repository* repo_ = nullptr;

    std::unique_ptr<OnnxDetector> detector_;

    QListWidget* nav_ = nullptr;
    QStackedWidget* stack_ = nullptr;

    QLabel* statusModel_ = nullptr;
    QLabel* statusWindowLevel_ = nullptr;
    QLabel* statusConf_ = nullptr;

    DetectionPage* detectionPage_ = nullptr;
    ReviewPage* reviewPage_ = nullptr;
    bool reviewImageRequested_ = false;
    int lastPageIndex_ = -1;
    bool revertingPage_ = false;
    ShortcutManager* shortcuts_ = nullptr;
    HistoryPage* historyPage_ = nullptr;
    LogsPage* logsPage_ = nullptr;
    SettingsPage* settingsPage_ = nullptr;
};

}
