// 设置页 —— 对应 Python 版 weldinspector/ui/pages/settings_page.py。
//
// 四组：运行参数 / 模型管理 / 缺陷与评定规则 / 数据统计。
#pragma once

#include <QWidget>
#include <memory>

// ⚠️ 前向声明必须在**全局命名空间**（详见 history_page.h 的同一条说明）。
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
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

private slots:
    void onSaveRuntime();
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

    // 运行参数
    QLineEdit* editOperator_ = nullptr;
    QDoubleSpinBox* spinConf_ = nullptr;
    QComboBox* comboSourceType_ = nullptr;
    QComboBox* comboImageType_ = nullptr;
    QComboBox* comboStandard_ = nullptr;
    QComboBox* comboSettings_ = nullptr;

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