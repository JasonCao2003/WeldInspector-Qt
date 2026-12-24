#pragma once

#include <QVector>
#include <QWidget>
#include <memory>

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

    // 重新查询并刷新表格
    void refresh();

    // 当前选中的影像 ID（多选，按表格行序）
    QVector<qint64> selectedImageIds() const;

private slots:
    void onQuery();
    void onReset();
    void onStatusChanged(int index);
    void onIncludeToggled(bool checked);
    void onRowDoubleClicked(int row, int column);
    void onSoftDelete();
    void onExportCsv();
    void onExportBatch();

    // 分页
    void onFirstPage();
    void onPrevPage();
    void onNextPage();
    void onLastPage();
    void onPageSizeChanged(int index);

private:
    void buildUi();
    // 从库里重查当前筛选条件下的影像
    void applyFilters();
    // 刷新分页控件（页码 / 按钮可用性）
    void updatePager();

    class MainWindow* mw_ = nullptr;
    Database* db_ = nullptr;
    Repository* repo_ = nullptr;

    int page_ = 0;
    int pageSize_ = 100;
    int totalCount_ = 0;
    int totalPages_ = 1;

    QComboBox* comboStatus_ = nullptr;
    QLineEdit* editKeyword_ = nullptr;
    QCheckBox* checkIncludeDeleted_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* labelSummary_ = nullptr;
    QPushButton* buttonDelete_ = nullptr;

    QComboBox* comboPageSize_ = nullptr;
    QPushButton* buttonFirst_ = nullptr;
    QPushButton* buttonPrev_ = nullptr;
    QPushButton* buttonNext_ = nullptr;
    QPushButton* buttonLast_ = nullptr;
    QLabel* labelPage_ = nullptr;
};

}