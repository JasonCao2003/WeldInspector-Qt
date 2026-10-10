// 主窗口与左侧导航。
//
// 对应 Python 版 weldinspector/ui/main_window.py，行为逐条对齐。
// 五个页面：**智能评片 / 人工复核 / 历史任务 / 日志 / 设置**。
//
// ⚠️ **模型实例挂在窗口上，不挂在任何页面上**。加载一次 ONNX 要 1~2 秒、
//    占 400MB 内存（detector_ 是 unique_ptr，见下）；页面之间来回切的时候
//    绝不能各load 各的 —— 既慢又会多占几百 MB。所以页面向 MainWindow 要
//    detector()，而不是自己 new 一个。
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

// ⚠️ 只前向声明，不 include 页面头文件：DetectionPage 也要用 MainWindow
//    （拿 paths/db/repo/detector），互相 include 会成环。前向声明 + cpp 里
//    include 是唯一干净的解法。
class DetectionPage;

// 以下页面在后续提交里落地。此刻类型还不存在，只留指针占位。
class ReviewPage;
class HistoryPage;
class LogsPage;
class SettingsPage;

/// 左侧导航的页序。索引同时是 QStackedWidget 的页号，
/// 所以顺序变了 nav、stack、_on_page_changed 三处要一起改。
enum PageIndex {
    kPageDetection = 0,  ///< 智能评片
    kPageReview = 1,     ///< 人工复核（AI 结果的人工复核）
    kPageHistory = 2,    ///< 历史任务
    kPageLogs = 3,       ///< 日志
    kPageSettings = 4,   ///< 设置
    kPageCount = 5,
};

/// 应用主窗口。
///
/// 只持有一份数据层引用（paths / db / repo）与一个模型（detector_）；
/// 五个页面都是它的子对象，切页时的刷新动作由 _on_page_changed 统一发起。
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    MainWindow(const AppPaths& paths, Database& db, Repository& repo,
               QWidget* parent = nullptr);
    ~MainWindow() override;

    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;

    // -- 给页面用的访问器 -------------------------------------------------

    AppPaths& paths() { return paths_; }
    Database& db() { return *db_; }
    Repository& repo() { return *repo_; }

    /// 当前模型；未加载时返回 nullptr（页面自己判空）。
    OnnxDetector* detector() { return detector_.get(); }
    bool isModelReady() const { return detector_ != nullptr; }

    DetectionPage* detectionPage() const { return detectionPage_; }

    /// 人工复核页。
    ReviewPage* reviewPage() const { return reviewPage_; }

    /// 切主题后重画工具栏图标（图标颜色是构建期烘进 QPixmap 的）。
    void refreshToolbarIcons();

    /// 当前所在页的下标（对应 kPage* 常量）。
    int currentPageIndex() const;

    /// 快捷键注册表（设置页的自定义界面要用它）。
    ShortcutManager* shortcuts() const { return shortcuts_; }

    /// 切到第 index 页（会自动触发该页的刷新钩子）。
    void gotoPage(int index);

    /// 跳到「人工复核」页并载入指定影像。
    ///
    /// 复查页没落地时退化成「只切页」，并在状态栏说明原因 —— 总比点下去
    /// 毫无反应强。
    void gotoReviewImage(qint64 imageId);

    /// 另存为：图片（PNG / JPEG / BMP / TIFF）+ 同名标注 JSON。
    ///
    /// ⚠️ 这是**唯一**的导出入口，转给人工复核的「另存为」—— 它持有用户
    /// 的全部人工修正，而且一次写出图片 + JSON。
    ///
    /// 原先的做法是「复核页在时走复核页，否则退回智能评片页」，而那条
    /// 退路只导 JSON 不导图。放在同一个菜单项下、名字也一样，用户拿到
    /// 哪一份全看当时停在哪个页面上 —— 这类「同名不同物」的重复入口
    /// 比没有入口更糟，已删除。
    void saveAs();

    /// 在系统文件管理器里打开日志目录。
    void openLogsDirectory();

    /// 加载（或热切换）ONNX 模型。
    ///
    /// @param onnxPath ONNX 的绝对路径。
    /// @param message  可选；非空时回填给人看的一句话结果说明。
    /// @return 是否加载成功。
    ///
    /// ⚠️ 成功路径**必须** `return true`。这里曾经抄错过一次，把
    ///    `setModelReady()`（void setter）的返回值当成了 ok，于是启动时的
    ///    「模型已加载」状态栏提示与默认阈值永远不生效、设置页的
    ///    「重新加载」永远弹「失败」—— 哪怕模型好好的。
    bool loadDetector(const QString& onnxPath, QString* message = nullptr);

protected:
    void closeEvent(QCloseEvent* event) override;

signals:
    /// 给状态栏的一句话提示（DR 子系统等子页面用它汇报进度）。
    ///
    /// ⚠️ signals 段**必须放在所有 public 成员之后**。放进 public 段中间
    ///    会让 moc 把后面那个 public 成员函数 `loadDetector` 当成信号，
    ///    于是在 mocs_compilation.cpp 里生成一份 stub，与 main_window.cpp
    ///    里的真定义撞成 "multiple definition of ... loadDetector"，链接失败。
    void uiStatusMessage(const QString& text);

private slots:
    /// 导航切页。刷新动作放在这里而不是各页自己 —— 页签切换是唯一的触发点。
    void onPageChanged(int index);

    /// 打开「设置」页（顶部菜单栏入口；左侧导航没有这一项）。
    void openSettings();

    /// 打开「日志」页（帮助菜单入口；左侧导航没有这一项）。
    void openLogs();

    void showAbout();
    void importImages();

private:
    /// 某一页在左侧导航里的行号；不在导航里（设置 / 日志）返回 -1。
    int navRowFor(int page) const;
    /// 收集工具栏 + 菜单的动作、从 QSettings 套用用户改过的快捷键。
    ///
    /// ⚠️ 必须在**所有页面建好之后**调 —— 工具栏动作这时才存在。
    void setupShortcuts();
    void buildUi();
    void setupActions();
    void setupStatusBar();

    /// 启动时按 app_setting 里记的 onnx_path 找模型并加载。
    void loadDetectorFromSettings();
    /// 把「直接丢进 models/ 的模型」登记进 model_registry 并设为当前。
    void adoptModel(const QString& onnxPath);

    AppPaths paths_;
    Database* db_ = nullptr;      ///< 不持有（栈上对象，见 main.cpp）
    Repository* repo_ = nullptr;  ///< 同上

    /// 模型。**唯一一份**，页面共享 —— 换模型就整体重建这个 unique_ptr。
    std::unique_ptr<OnnxDetector> detector_;

    QListWidget* nav_ = nullptr;
    QStackedWidget* stack_ = nullptr;

    /// 状态栏右侧常驻的三段：模型名 + 窗宽窗位读数 + 默认阈值。
    QLabel* statusModel_ = nullptr;
    QLabel* statusWindowLevel_ = nullptr;
    QLabel* statusConf_ = nullptr;

    // ⚠️ 页面一律用**非拥有**裸指针：QStackedWidget::addWidget() 会把页面
    //    reparent 到自己名下并负责析构。这里再挂一层 unique_ptr 就是二次
    //    析构（double free）。跨文件只暴露指针、不暴露所有权。
    DetectionPage* detectionPage_ = nullptr;
    ReviewPage* reviewPage_ = nullptr;
    /// 本次进入人工复核是否带着指定影像（由 gotoReviewImage 置位）。
    /// 见 MainWindow::onPageChanged 里的说明。
    bool reviewImageRequested_ = false;
    /// 上一次所在的页（用于「离开人工复核前提示未确认改动」）。
    int lastPageIndex_ = -1;
    /// 正在把导航切回复核页（挡住 onPageChanged 重入）。
    bool revertingPage_ = false;
    ShortcutManager* shortcuts_ = nullptr;
    HistoryPage* historyPage_ = nullptr;
    LogsPage* logsPage_ = nullptr;
    SettingsPage* settingsPage_ = nullptr;
};

}  // namespace weld
