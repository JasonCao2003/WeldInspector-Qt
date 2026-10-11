// 设置页 —— 对应 Python 版 weldinspector/ui/pages/settings_page.py。
//
// 顶部按钮切换四个子模块：参数 / 标准 / 数据 / 界面
//   * 参数 = 运行参数 + 模型管理
//   * 标准 = 缺陷类别 + 评定判据
//   * 数据 = 数据统计 / 目录
//   * 界面 = 界面主题 / 缩放 + 快捷键
#pragma once

#include <QList>
#include <QWidget>
#include <memory>

// ⚠️ 前向声明必须在**全局命名空间**（详见 history_page.h 的同一条说明）。
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QStackedWidget;
class QTableWidget;

namespace weld {

class Database;
class Repository;

class SettingsPage : public QWidget {
    Q_OBJECT

public:
    explicit SettingsPage(class MainWindow* mainWindow);

    /// 从数据库重新载入全部控件（模型装完、规则改完都靠它刷新）。
    void reload();

signals:
    /// 滚轮缩放步长（%）变化，供上层实时套到人工复核的画布上。
    void zoomStepChanged(int percent);

protected:
    /// 监听设置页里各表格 viewport 的 Resize / Show，重跑自适应列宽 ——
    /// 让列宽随窗口大小「内容为主 + 填满剩余」地调整。
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void onSaveRuntime();

    void onThemeChanged();
    void onZoomStepChanged(int percent);
    void onImportModel();
    void onReloadModel();
    void onSetActiveModel();
    void onDeleteModel();
    void onEditDefectClass();
    void onAddEvaluationSetting();
    void onDeleteEvaluationSetting();
    void onAddRule();
    void onDeleteRule();
    void onOpenDataDir();
    void onChangeDataDir();

    // -- 快捷键 -------------------------------------------------------------
    void onResetShortcuts();

    /// 重建快捷键表。
    ///
    /// 是 slot 而不只是私有方法：它正是「改表格 → 触发自己的槽 → 又改表格」
    /// 那条递归路径的一环，需要能被测试单独调用（`onResetShortcuts` 会弹
    /// 确认框，离屏下会卡住，测不了）。
    void reloadShortcuts();

private:
    void buildUi();
    void reloadRuntime();
    void reloadInterface();
    void reloadModels();
    void reloadDefectClasses();
    void reloadEvaluationSettings();
    void reloadRules();
    void reloadDataStats();
    /// 刷新冲突提示。返回冲突条数（0 表示全部正常）。
    int refreshShortcutConflicts();

    class MainWindow* mw_ = nullptr;
    Database* db_ = nullptr;
    Repository* repo_ = nullptr;

    /// 子模块堆叠（与顶部按钮一一对应，下标自 0 起）。
    QStackedWidget* stack_ = nullptr;

    /// 需要「内容为主 + 填满剩余」自适应列宽的表格。eventFilter 靠它反查
    /// 事件来自哪张表。
    QList<QTableWidget*> autoFitTables_;

    // 运行参数
    QLineEdit* editOperator_ = nullptr;
    QDoubleSpinBox* spinConf_ = nullptr;
    QComboBox* comboSourceType_ = nullptr;
    QComboBox* comboImageType_ = nullptr;
    QComboBox* comboStandard_ = nullptr;
    QComboBox* comboSettings_ = nullptr;

    QComboBox* comboTheme_ = nullptr;
    QSpinBox* spinZoomStep_ = nullptr;

    // 模型管理
    QTableWidget* tableModels_ = nullptr;

    // 缺陷类别 / 评定配置 / 判据
    QTableWidget* tableDefectClasses_ = nullptr;
    QComboBox* comboEvaluationSetting_ = nullptr;
    QTableWidget* tableRules_ = nullptr;

    // 快捷键
    QTableWidget* tableShortcuts_ = nullptr;
    /// 重入闸：防止「重建表格 → 触发信号 → 又重建」成环。
    /// 曾经的崩溃（点设置页即闪退）就是这个环，详见 reloadShortcuts。
    bool updatingShortcuts_ = false;
    QLabel* labelShortcutStatus_ = nullptr;

    // 数据统计
    QLabel* labelStats_ = nullptr;
};

}  // namespace weld