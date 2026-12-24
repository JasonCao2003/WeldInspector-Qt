#pragma once

#include <QStringList>
#include <QVector>
#include <QWidget>

#include "app/logging.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QTimer;

namespace weld {

class MainWindow;

inline constexpr int kLogsRefreshIntervalMs = 2000;

inline constexpr int kLogsReadLimit = 2000;

class LogsPage : public QWidget {
    Q_OBJECT

public:
    explicit LogsPage(MainWindow* owner);
    ~LogsPage() override;

    // 在系统文件管理器里打开日志目录（页面底部的「打开日志目录」按钮用它）
    void openDir();

public slots:
    // 按当前筛选条件重新读一遍日志
    void reload();

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private slots:
    void onCopySelected();
    void onClearLogs();

    // 分页
    void onFirstPage();
    void onPrevPage();
    void onNextPage();
    void onLastPage();
    void onPageSizeChanged(int index);

private:
    void buildUi();
    // 把当前页的记录填进表格
    void fillTable();
    // 刷新分页控件（页码 / 按钮可用性）
    void updatePager();
    // 表格右侧按钮栏的即时反馈文案
    void setStatus(const QString& text);

    MainWindow* mw_ = nullptr;

    QComboBox* comboCategory_ = nullptr;
    QComboBox* comboLevel_ = nullptr;
    QLineEdit* editKeyword_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* labelSummary_ = nullptr;
    QLabel* labelStatus_ = nullptr;

    QComboBox* comboPageSize_ = nullptr;
    QPushButton* buttonFirst_ = nullptr;
    QPushButton* buttonPrev_ = nullptr;
    QPushButton* buttonNext_ = nullptr;
    QPushButton* buttonLast_ = nullptr;
    QLabel* labelPage_ = nullptr;

    QVector<LogEntry> entries_;
    int page_ = 0;
    int pageSize_ = 200;
    int totalCount_ = 0;
    int totalPages_ = 1;

    QTimer* timer_ = nullptr;
};

}
