// 日志页。
//
// 对应 Python 版 weldinspector/ui/pages/logs_page.py，行为逐条对齐。
//
// 把落盘的三路日志（**检测日志** / **错误日志** / **应用日志**）在界面里按条件
// 查出来，省得用户去翻目录。
//
// ⚠️ **自动刷新只在本页可见时跑**（showEvent 起、hideEvent 停）。后台不写
//    日志文件的时候每 2 秒刷一次毫无意义，还会让表格在用户选中某行时「自己
//    跳走」—— 那比不刷新还烦人。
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

/// 自动刷新间隔（毫秒）。与 Python 版一致。
inline constexpr int kLogsRefreshIntervalMs = 2000;

/// 每次筛选最多读取的记录数（分页在内存里做，翻页不重读文件）。
///
/// 原先由界面上的「行数」下拉框控制（默认 `kLogMaxEntries`）。该下拉框已移除，
/// 改成一个固定的、足够看的读取上限。
inline constexpr int kLogsReadLimit = 2000;

/// 日志查看页。
class LogsPage : public QWidget {
    Q_OBJECT

public:
    explicit LogsPage(MainWindow* owner);
    ~LogsPage() override;

    /// 在系统文件管理器里打开日志目录（页面底部的「打开日志目录」按钮用它）。
    void openDir();

public slots:
    /// 按当前筛选条件重新读一遍日志。
    void reload();

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private slots:
    void onCopySelected();
    void onClearLogs();

    // -- 分页 ---------------------------------------------------------------
    void onFirstPage();
    void onPrevPage();
    void onNextPage();
    void onLastPage();
    void onPageSizeChanged(int index);

private:
    void buildUi();
    /// 把当前页的记录填进表格。
    void fillTable();
    /// 刷新分页控件（页码 / 按钮可用性）。
    void updatePager();
    /// 表格右侧按钮栏的即时反馈文案。
    void setStatus(const QString& text);

    MainWindow* mw_ = nullptr;

    QComboBox* comboCategory_ = nullptr;
    QComboBox* comboLevel_ = nullptr;
    QLineEdit* editKeyword_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* labelSummary_ = nullptr;
    QLabel* labelStatus_ = nullptr;

    // 分页：当前页（0 起）、每页条数、总条数 / 总页数。
    QComboBox* comboPageSize_ = nullptr;
    QPushButton* buttonFirst_ = nullptr;
    QPushButton* buttonPrev_ = nullptr;
    QPushButton* buttonNext_ = nullptr;
    QPushButton* buttonLast_ = nullptr;
    QLabel* labelPage_ = nullptr;

    /// 当前筛选读出的全部记录（已按时间倒序）。分页只在内存里切片。
    QVector<LogEntry> entries_;
    int page_ = 0;
    int pageSize_ = 200;
    int totalCount_ = 0;
    int totalPages_ = 1;

    /// 自动刷新定时器。**必须**在 hideEvent 与析构里都停掉 ——
    /// 离开本页还在跑会白白读文件，离开窗口后还跑就是在给已析构的
    /// MainWindow 找麻烦。
    QTimer* timer_ = nullptr;
};

}  // namespace weld
