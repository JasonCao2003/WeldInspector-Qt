#pragma once

#include <QList>
#include <QWidget>
#include <memory>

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

    // 从数据库重新载入全部控件（模型装完、规则改完都靠它刷新）
    void reload();

signals:
    // 滚轮缩放步长（%）变化，供上层实时套到人工复核的画布上
    void zoomStepChanged(int percent);

protected:
    // 表格显示或尺寸变化时重新计算列宽。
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

    // 快捷键
    void onResetShortcuts();

    // 重建快捷键表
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
    // 刷新冲突提示
    int refreshShortcutConflicts();

    class MainWindow* mw_ = nullptr;
    Database* db_ = nullptr;
    Repository* repo_ = nullptr;

    QStackedWidget* stack_ = nullptr;

    QList<QTableWidget*> autoFitTables_;

    QLineEdit* editOperator_ = nullptr;
    QDoubleSpinBox* spinConf_ = nullptr;
    QComboBox* comboSourceType_ = nullptr;
    QComboBox* comboImageType_ = nullptr;
    QComboBox* comboStandard_ = nullptr;
    QComboBox* comboSettings_ = nullptr;

    QComboBox* comboTheme_ = nullptr;
    QSpinBox* spinZoomStep_ = nullptr;

    QTableWidget* tableModels_ = nullptr;

    QTableWidget* tableDefectClasses_ = nullptr;
    QComboBox* comboEvaluationSetting_ = nullptr;
    QTableWidget* tableRules_ = nullptr;

    QTableWidget* tableShortcuts_ = nullptr;
    bool updatingShortcuts_ = false;
    QLabel* labelShortcutStatus_ = nullptr;

    QLabel* labelStats_ = nullptr;
};

}