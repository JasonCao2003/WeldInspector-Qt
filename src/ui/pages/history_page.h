// 历史任务页 —— 对应 Python 版 weldinspector/ui/pages/history_page.py。
//
// 过往检测记录的检索、软删除与恢复、导出 CSV。
#pragma once

#include <QWidget>
#include <memory>

// ⚠️ 前向声明必须在**全局命名空间**。写成 `class QLabel*` 又放在 namespace weld 里，
//    名字会解析成 weld::QLabel（不存在），报「不完全类型」。
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace weld {

class Database;
class Repository;

class HistoryPage : public QWidget {
    Q_OBJECT

public:
    explicit HistoryPage(class MainWindow* mainWindow);

    /// 重新查询并刷新表格。
    void refresh();

private slots:
    void onQuery();
    void onReset();
    void onStatusChanged(int index);
    void onIncludeToggled(bool checked);
    void onRowDoubleClicked(int row, int column);
    void onGotoReview();
    void onSoftDelete();
    void onRestore();
    void onExportCsv();

private:
    void buildUi();
    void reloadTable();
    /// 从库里重查当前筛选条件下的影像。
    void applyFilters();

    class MainWindow* mw_ = nullptr;
    Database* db_ = nullptr;
    Repository* repo_ = nullptr;

    /// 当前表格对应的影像 ID（表格行 -> image_id）。
    QVector<qint64> rowImageIds_;

    // 前向声明的类型（见文件顶部）。
    QComboBox* comboStatus_ = nullptr;
    QLineEdit* editKeyword_ = nullptr;
    QCheckBox* checkIncludeDeleted_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* labelSummary_ = nullptr;
    QPushButton* buttonReview_ = nullptr;
    QPushButton* buttonDelete_ = nullptr;
    QPushButton* buttonRestore_ = nullptr;
};

}  // namespace weld