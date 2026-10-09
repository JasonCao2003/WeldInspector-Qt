// 日志页。
//
// 对应 Python 版 weldinspector/ui/pages/logs_page.py，行为逐条对齐。
//
// 把落盘的三路日志（**检测日志** / **错误日志** / 应用日志）在界面里按条件
// 查出来，省得用户去翻目录。
//
// ⚠️ **自动刷新只在本页可见时跑**（showEvent 起、hideEvent 停）。后台不写
//    日志文件的时候每 2 秒刷一次毫无意义，还会让表格在用户选中某行时「自己
//    跳走」—— 那比不刷新还烦人。
#pragma once

#include <QStringList>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTimer;

namespace weld {

class MainWindow;

/// 自动刷新间隔（毫秒）。与 Python 版一致。
inline constexpr int kLogsRefreshIntervalMs = 2000;

/// 日志查看页。
class LogsPage : public QWidget {
    Q_OBJECT

public:
    explicit LogsPage(MainWindow* owner);
    ~LogsPage() override;

    /// 在系统文件管理器里打开日志目录（菜单「帮助 → 打开日志目录」也走这里）。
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

private:
    void buildUi();
    /// 表格右侧按钮栏的即时反馈文案。
    void setStatus(const QString& text);

    MainWindow* mw_ = nullptr;

    QComboBox* comboCategory_ = nullptr;
    QComboBox* comboLevel_ = nullptr;
    QLineEdit* editKeyword_ = nullptr;
    QSpinBox* spinLimit_ = nullptr;
    QCheckBox* checkArchived_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* labelSummary_ = nullptr;
    QLabel* labelStatus_ = nullptr;

    /// 自动刷新定时器。**必须**在 hideEvent 与析构里都停掉 ——
    /// 离开本页还在跑会白白读文件，离开窗口后还跑就是在给已析构的
    /// MainWindow 找麻烦。
    QTimer* timer_ = nullptr;
};

}  // namespace weld