// 历史任务页 —— 对应 Python 版 weldinspector/ui/pages/history_page.py。
//
// 过往检测记录的检索、软删除与恢复、导出 CSV。
#pragma once

#include <QVector>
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

    /// 当前选中的影像 ID（多选，按表格行序）。供批量操作与测试用。
    QVector<qint64> selectedImageIds() const;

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
    void onExportBatch();

    // -- 分页 ---------------------------------------------------------------
    void onFirstPage();
    void onPrevPage();
    void onNextPage();
    void onLastPage();
    void onPageSizeChanged(int index);

private:
    void buildUi();
    /// 从库里重查当前筛选条件下的影像。
    void applyFilters();
    /// 刷新分页控件（页码 / 按钮可用性）。
    void updatePager();

    class MainWindow* mw_ = nullptr;
    Database* db_ = nullptr;
    Repository* repo_ = nullptr;

    /// 分页：当前页（0 起）、每页条数、总条数 / 总页数。
    int page_ = 0;
    int pageSize_ = 100;
    int totalCount_ = 0;
    int totalPages_ = 1;

    // 前向声明的类型（见文件顶部）。
    QComboBox* comboStatus_ = nullptr;
    QLineEdit* editKeyword_ = nullptr;
    QCheckBox* checkIncludeDeleted_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* labelSummary_ = nullptr;
    QPushButton* buttonReview_ = nullptr;
    QPushButton* buttonDelete_ = nullptr;
    QPushButton* buttonRestore_ = nullptr;

    // 分页控件。
    QComboBox* comboPageSize_ = nullptr;
    QPushButton* buttonFirst_ = nullptr;
    QPushButton* buttonPrev_ = nullptr;
    QPushButton* buttonNext_ = nullptr;
    QPushButton* buttonLast_ = nullptr;
    QLabel* labelPage_ = nullptr;
};

}  // namespace weld