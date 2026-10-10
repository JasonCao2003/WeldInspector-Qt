#include "ui/pages/logs_page.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QBrush>
#include <QCheckBox>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollBar>
#include <QSpinBox>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include "app/logging.h"
#include "ui/main_window.h"
#include "ui/table_utils.h"

namespace weld {
namespace {

constexpr const char* kLogger = "weldinspector.ui.logs";

/// 「全部」类别：三个文件一起看。
constexpr const char* kCategoryAll = "all";

/// 级别下拉框的选项。
///
/// ⚠️ 「仅错误」「错误 + 警告」都不是**单个**级别，而是集合 —— 所以下面
///    kLevelSets 用 QStringList 表达，readEntries 的 levels 参数也是列表。
///    写成单值的话「仅错误」会漏掉 CRITICAL（比 ERROR 还严重的那种）。
struct LevelChoice {
    const char* label;
    const char* key;
};

constexpr LevelChoice kLevelChoices[] = {
    {"全部级别", ""},        // 空 key ⇒ 不筛
    {"仅错误", "ERROR"},
    {"错误 + 警告", "WARNING"},
    {"仅信息", "INFO"},
};

/// key -> readEntries 要的级别集合。空 key（全部级别）返回空列表，
/// readEntries 见到空列表即不筛。
QStringList levelsFor(const QString& key) {
    if (key == QLatin1String("ERROR"))
        return {QStringLiteral("ERROR"), QStringLiteral("CRITICAL")};
    if (key == QLatin1String("WARNING"))
        return {QStringLiteral("WARNING"), QStringLiteral("ERROR"), QStringLiteral("CRITICAL")};
    if (key == QLatin1String("INFO")) return {QStringLiteral("INFO")};
    return {};
}

}  // namespace

LogsPage::LogsPage(MainWindow* owner) : QWidget(owner), mw_(owner) {
    buildUi();

    // 定时器**不自动启动**：首次启动与 showEvent 里各 reload 一次即可。
    // 构造阶段控件已建好，可以直接读。
    timer_ = new QTimer(this);
    timer_->setInterval(kLogsRefreshIntervalMs);
    connect(timer_, &QTimer::timeout, this, &LogsPage::reload);

    reload();
}

LogsPage::~LogsPage() {
    // 析构时显式停：hideEvent 在某些销毁路径下不会被调用（父窗口先析构）。
    if (timer_ != nullptr) timer_->stop();
}

void LogsPage::buildUi() {
    auto* root = new QVBoxLayout(this);

    // ---- 顶部筛选栏 ----
    auto* bar = new QHBoxLayout();
    bar->addWidget(new QLabel(QStringLiteral("类别"), this));

    // 类别选项直接取 logCategories()（app/detect/error 三个），
    // 再补一个「全部」。不要在这里另抄一份文件名 ——
    // 日志实现改了名字而界面没跟上，表现是「选了下拉框却没日志」。
    comboCategory_ = new QComboBox(this);
    for (const Category& category : logCategories())
        comboCategory_->addItem(category.label, category.key);
    comboCategory_->addItem(QStringLiteral("全部"), QString::fromLatin1(kCategoryAll));
    connect(comboCategory_, &QComboBox::currentIndexChanged, this, &LogsPage::reload);
    bar->addWidget(comboCategory_);

    bar->addWidget(new QLabel(QStringLiteral("级别"), this));
    comboLevel_ = new QComboBox(this);
    for (const LevelChoice& choice : kLevelChoices)
        comboLevel_->addItem(QString::fromUtf8(choice.label), QString::fromUtf8(choice.key));
    connect(comboLevel_, &QComboBox::currentIndexChanged, this, &LogsPage::reload);
    bar->addWidget(comboLevel_);

    bar->addWidget(new QLabel(QStringLiteral("关键字"), this));
    editKeyword_ = new QLineEdit(this);
    editKeyword_->setPlaceholderText(QStringLiteral("按文件名 / 消息内容过滤"));
    editKeyword_->setMaximumWidth(260);
    connect(editKeyword_, &QLineEdit::returnPressed, this, &LogsPage::reload);
    bar->addWidget(editKeyword_);

    bar->addWidget(new QLabel(QStringLiteral("行数"), this));
    spinLimit_ = new QSpinBox(this);
    spinLimit_->setRange(50, 20000);
    spinLimit_->setSingleStep(200);
    spinLimit_->setValue(kLogMaxEntries);  ///< 每个文件只留这么多，默认就取满
    spinLimit_->setSuffix(QStringLiteral(" 行"));
    spinLimit_->setToolTip(QStringLiteral("每个日志文件最多保留 %1 条，超出只显示最近的")
                               .arg(kLogMaxEntries));
    connect(spinLimit_, &QSpinBox::valueChanged, this, &LogsPage::reload);
    bar->addWidget(spinLimit_);

    checkArchived_ = new QCheckBox(QStringLiteral("含历史轮转文件"), this);
    checkArchived_->setToolTip(QStringLiteral("按天切分，最多保留 %1 天")
                                   .arg(kLogBackupDays));
    connect(checkArchived_, &QCheckBox::toggled, this, &LogsPage::reload);
    bar->addWidget(checkArchived_);

    auto* buttonRefresh = new QPushButton(QStringLiteral("刷新"), this);
    connect(buttonRefresh, &QPushButton::clicked, this, &LogsPage::reload);
    bar->addWidget(buttonRefresh);
    bar->addStretch(1);

    root->addLayout(bar);

    labelSummary_ = new QLabel(QString(), this);
    labelSummary_->setStyleSheet(QStringLiteral("color:#909399;"));
    root->addWidget(labelSummary_);

    table_ = new QTableWidget(0, 4, this);
    table_->setHorizontalHeaderLabels({QStringLiteral("时间"), QStringLiteral("级别"),
                                       QStringLiteral("来源"), QStringLiteral("内容")});
    table_->verticalHeader()->setVisible(false);
    table_->setSelectionBehavior(QAbstractItemView::SelectionBehavior::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SelectionMode::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::EditTrigger::NoEditTriggers);
    // 日志正文常有超长行（traceback），换行会让时间列被撑得没法看。
    table_->setWordWrap(false);
    root->addWidget(table_, 1);

    // ---- 底部按钮 ----
    auto* buttonRow = new QHBoxLayout();
    auto* buttonCopy = new QPushButton(QStringLiteral("复制选中行"), this);
    connect(buttonCopy, &QPushButton::clicked, this, &LogsPage::onCopySelected);
    auto* buttonOpen = new QPushButton(QStringLiteral("打开日志目录"), this);
    connect(buttonOpen, &QPushButton::clicked, this, &LogsPage::openDir);
    auto* buttonClear = new QPushButton(QStringLiteral("清空日志"), this);
    connect(buttonClear, &QPushButton::clicked, this, &LogsPage::onClearLogs);
    buttonRow->addWidget(buttonCopy);
    buttonRow->addWidget(buttonOpen);
    buttonRow->addWidget(buttonClear);
    buttonRow->addStretch(1);
    labelStatus_ = new QLabel(QString(), this);
    labelStatus_->setStyleSheet(QStringLiteral("color:#909399;"));
    buttonRow->addWidget(labelStatus_);
    root->addLayout(buttonRow);

    root->addWidget(new QLabel(
        QStringLiteral("<span style='color:#909399'>检测日志每张图一条摘要；错误日志只收 ERROR "
                       "及以上，带 traceback。每个日志文件最多保留最近 %1 条记录，"
                       "按天切分最多保留 %2 天。</span>")
            .arg(kLogMaxEntries)
            .arg(kLogBackupDays),
        this));
}

// -- 刷新 -------------------------------------------------------------------

void LogsPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    // 切进来先刷一次再起定时器：定时器要等 2 秒才第一次触发，
    // 不先刷会看到上一页残留的空表。
    reload();
    if (timer_ != nullptr) timer_->start();
}

void LogsPage::hideEvent(QHideEvent* event) {
    // 必须停：后台不写日志时刷屏没有意义，而且会把用户的选中行刷掉。
    if (timer_ != nullptr) timer_->stop();
    QWidget::hideEvent(event);
}

void LogsPage::reload() {
    // 保留滚动位置：每 2 秒刷一次，光标在底部时跳回顶部会让人根本读不下去。
    const int scroll = table_->verticalScrollBar()->value();

    const QString category = comboCategory_->currentData().toString();
    const QString levelKey = comboLevel_->currentData().toString();
    const int limit = spinLimit_->value();
    const QString keyword = editKeyword_->text().trimmed();
    const bool includeArchived = checkArchived_->isChecked();

    // 先列全量文件，再按类别 / 是否含历史文件过滤 —— listLogFiles 已经
    // 按「新 → 旧」排好序，readEntries 顺着这个顺序倒着读，
    // 凑够 limit 就停，出来的自然是最新的一批。
    QVector<LogFileInfo> files = listLogFiles(mw_->paths().logsDir());
    QStringList paths;
    qint64 totalSize = 0;
    for (const LogFileInfo& info : files) {
        totalSize += info.size;
        if (category != QLatin1String(kCategoryAll) && info.category != category) continue;
        if (!includeArchived && info.archived) continue;
        paths << info.path;
    }

    // readEntries 已经把 traceback 续行并回所属记录（见 logging.cpp）。
    const QVector<LogEntry> entries =
        readEntries(paths, limit, levelsFor(levelKey), keyword);

    table_->setRowCount(entries.size());
    fitColumns(table_, {0.85, 0.5, 1.0, 4.2}, 52);
    for (int row = 0; row < entries.size(); ++row) {
        const LogEntry& entry = entries.at(row);
        const QStringList cells = {entry.time, levelLabel(entry.level), entry.source,
                                   entry.message};
        for (int column = 0; column < cells.size(); ++column) {
            auto* item = new QTableWidgetItem(cells.at(column));
            item->setToolTip(cells.at(column));
            if (column == 1)
                item->setForeground(QBrush(QColor(levelColor(entry.level))));
            else if (column == 2 && entry.source == QLatin1String("detect"))
                // 检测日志的 source 固定是 detect，染成蓝色一眼区分来源。
                item->setForeground(QBrush(QColor(QStringLiteral("#409eff"))));
            table_->setItem(row, column, item);
        }
    }

    // 汇总行里的类别名用下拉框当前项的文本：「全部」在 logCategories() 里
    // 没有对应项，findData 找不到就会显示成空白。
    QString categoryName = comboCategory_->currentText();
    if (categoryName.isEmpty()) categoryName = QStringLiteral("全部");
    if (files.isEmpty()) {
        labelSummary_->setText(QStringLiteral("「%1」显示 %2 条（日志目录为空：%3）")
                                   .arg(categoryName)
                                   .arg(entries.size())
                                   .arg(mw_->paths().logsDir()));
    } else {
        labelSummary_->setText(QStringLiteral("「%1」显示 %2 条（共 %3 个日志文件，%4 KB，目录 %5）")
                                   .arg(categoryName)
                                   .arg(entries.size())
                                   .arg(files.size())
                                   .arg(double(totalSize) / 1024.0, 0, 'f', 1)
                                   .arg(mw_->paths().logsDir()));
    }
    setStatus(QStringLiteral("表格显示 %1 行（最多 %2 行）").arg(entries.size()).arg(limit));

    table_->verticalScrollBar()->setValue(
        qMin(scroll, qMax(table_->rowCount() - 1, 0)));
}

void LogsPage::setStatus(const QString& text) {
    if (labelStatus_ != nullptr) labelStatus_->setText(text);
}

// -- 操作 -------------------------------------------------------------------

void LogsPage::onCopySelected() {
    const int row = table_->currentRow();
    if (row < 0 || row >= table_->rowCount()) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选中一行。"));
        return;
    }
    QStringList parts;
    for (int column = 0; column < table_->columnCount(); ++column) {
        const QTableWidgetItem* item = table_->item(row, column);
        if (item != nullptr) parts << item->text();
    }
    // 换行分隔而不是空格：日志正文里可能就有空格，粘到记事本还能分列。
    QApplication::clipboard()->setText(parts.join(QStringLiteral(" | ")));
    setStatus(QStringLiteral("已复制到剪贴板"));
}

void LogsPage::openDir() {
    const QString directory = mw_->paths().logsDir();
    // 目录可能还不存在（第一次点「打开日志目录」）；先建再开，
    // 否则用户看到的是「找不到文件」而不是一个空的日志目录。
    QDir().mkpath(directory);
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(directory)))
        QMessageBox::information(this, QStringLiteral("日志目录"), directory);
}

void LogsPage::onClearLogs() {
    const QString directory = mw_->paths().logsDir();
    const QString question =
        QStringLiteral("清空 %1 下的全部日志（含历史轮转文件）？\n"
                       "应用会继续运行并继续写日志，但已记录的日志无法恢复。")
            .arg(directory);
    if (QMessageBox::question(this, QStringLiteral("确认清空"), question) !=
        QMessageBox::StandardButton::Yes)
        return;

    // clearLogs 是**截断**而不是删文件：文件句柄还被 Logger 攥着，
    // unlink 之后写入会进到已删除的 inode，日志就凭空消失了。
    const int cleared = clearLogs(directory);
    Logger::instance().app(QStringLiteral("INFO"), QString::fromLatin1(kLogger),
                           QStringLiteral("用户在界面上清空了日志（%1 个文件）").arg(cleared));
    reload();
    setStatus(QStringLiteral("已清空 %1 个日志文件").arg(cleared));
}

}  // namespace weld