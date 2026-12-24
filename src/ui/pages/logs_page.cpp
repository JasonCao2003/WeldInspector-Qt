#include "ui/pages/logs_page.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QBrush>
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
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

#include "app/logging.h"
#include "ui/main_window.h"
#include "ui/message_box.h"
#include "ui/table_utils.h"

namespace weld {
namespace {

constexpr const char* kLogger = "weldinspector.ui.logs";

constexpr const char* kCategoryAll = "all";

struct LevelChoice {
    const char* label;
    const char* key;
};

constexpr LevelChoice kLevelChoices[] = {
    {"全部级别", ""},
    {"仅错误", "ERROR"},
    {"错误 + 警告", "WARNING"},
    {"仅信息", "INFO"},
};

// 把级别下拉框的 key 转成要读取的级别集合
QStringList levelsFor(const QString& key) {
    if (key == QLatin1String("ERROR"))
        return {QStringLiteral("ERROR"), QStringLiteral("CRITICAL")};
    if (key == QLatin1String("WARNING"))
        return {QStringLiteral("WARNING"), QStringLiteral("ERROR"), QStringLiteral("CRITICAL")};
    if (key == QLatin1String("INFO")) return {QStringLiteral("INFO")};
    return {};
}

}

LogsPage::LogsPage(MainWindow* owner) : QWidget(owner), mw_(owner) {
    buildUi();

    timer_ = new QTimer(this);
    timer_->setInterval(kLogsRefreshIntervalMs);
    connect(timer_, &QTimer::timeout, this, &LogsPage::reload);

    reload();
}

LogsPage::~LogsPage() {
    if (timer_ != nullptr) timer_->stop();
}

void LogsPage::buildUi() {
    auto* root = new QVBoxLayout(this);

    auto* bar = new QHBoxLayout();
    bar->addWidget(new QLabel(QStringLiteral("类别"), this));

    comboCategory_ = new QComboBox(this);
    for (const Category& category : logCategories())
        comboCategory_->addItem(category.label, category.key);
    comboCategory_->addItem(QStringLiteral("全部"), QString::fromLatin1(kCategoryAll));
    connect(comboCategory_, &QComboBox::currentIndexChanged, this,
            [this] { page_ = 0; reload(); });
    bar->addWidget(comboCategory_);

    bar->addWidget(new QLabel(QStringLiteral("级别"), this));
    comboLevel_ = new QComboBox(this);
    for (const LevelChoice& choice : kLevelChoices)
        comboLevel_->addItem(QString::fromUtf8(choice.label), QString::fromUtf8(choice.key));
    connect(comboLevel_, &QComboBox::currentIndexChanged, this,
            [this] { page_ = 0; reload(); });
    bar->addWidget(comboLevel_);

    bar->addWidget(new QLabel(QStringLiteral("关键字"), this));
    editKeyword_ = new QLineEdit(this);
    editKeyword_->setPlaceholderText(QStringLiteral("按文件名 / 消息内容过滤"));
    editKeyword_->setMaximumWidth(260);
    connect(editKeyword_, &QLineEdit::returnPressed, this,
            [this] { page_ = 0; reload(); });
    bar->addWidget(editKeyword_);

    auto* buttonRefresh = new QPushButton(QStringLiteral("刷新"), this);
    connect(buttonRefresh, &QPushButton::clicked, this, [this] { page_ = 0; reload(); });
    bar->addWidget(buttonRefresh);
    bar->addStretch(1);

    root->addLayout(bar);

    table_ = new QTableWidget(0, 4, this);
    table_->setHorizontalHeaderLabels({QStringLiteral("时间"), QStringLiteral("级别"),
                                       QStringLiteral("来源"), QStringLiteral("内容")});
    table_->verticalHeader()->setVisible(false);
    table_->setSelectionBehavior(QAbstractItemView::SelectionBehavior::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SelectionMode::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::EditTrigger::NoEditTriggers);
    table_->setWordWrap(false);
    root->addWidget(table_, 1);

    auto* pagerRow = new QHBoxLayout();
    pagerRow->addWidget(new QLabel(QStringLiteral("每页"), this));
    comboPageSize_ = new QComboBox(this);
    comboPageSize_->setObjectName(QStringLiteral("logsPageSize"));
    for (int size : {100, 200, 500, 1000})
        comboPageSize_->addItem(QString::number(size), size);
    comboPageSize_->setCurrentIndex(1);
    connect(comboPageSize_, &QComboBox::currentIndexChanged, this,
            &LogsPage::onPageSizeChanged);
    pagerRow->addWidget(comboPageSize_);
    pagerRow->addStretch(1);

    buttonFirst_ = new QPushButton(QStringLiteral("首页"), this);
    buttonFirst_->setObjectName(QStringLiteral("logsFirst"));
    buttonPrev_ = new QPushButton(QStringLiteral("上一页"), this);
    buttonPrev_->setObjectName(QStringLiteral("logsPrev"));
    labelPage_ = new QLabel(this);
    labelPage_->setObjectName(QStringLiteral("logsPageLabel"));
    labelPage_->setMinimumWidth(96);
    labelPage_->setAlignment(Qt::AlignCenter);
    buttonNext_ = new QPushButton(QStringLiteral("下一页"), this);
    buttonNext_->setObjectName(QStringLiteral("logsNext"));
    buttonLast_ = new QPushButton(QStringLiteral("末页"), this);
    buttonLast_->setObjectName(QStringLiteral("logsLast"));
    connect(buttonFirst_, &QPushButton::clicked, this, &LogsPage::onFirstPage);
    connect(buttonPrev_, &QPushButton::clicked, this, &LogsPage::onPrevPage);
    connect(buttonNext_, &QPushButton::clicked, this, &LogsPage::onNextPage);
    connect(buttonLast_, &QPushButton::clicked, this, &LogsPage::onLastPage);
    pagerRow->addWidget(buttonFirst_);
    pagerRow->addWidget(buttonPrev_);
    pagerRow->addWidget(labelPage_);
    pagerRow->addWidget(buttonNext_);
    pagerRow->addWidget(buttonLast_);
    root->addLayout(pagerRow);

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

    labelSummary_ = new QLabel(QString(), this);
    labelSummary_->setStyleSheet(QStringLiteral("color:#909399;"));
    root->addWidget(labelSummary_);
}


void LogsPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    reload();
    if (timer_ != nullptr) timer_->start();
}

void LogsPage::hideEvent(QHideEvent* event) {
    if (timer_ != nullptr) timer_->stop();
    QWidget::hideEvent(event);
}

void LogsPage::reload() {
    const int scroll = table_->verticalScrollBar()->value();

    const QString category = comboCategory_->currentData().toString();
    const QString levelKey = comboLevel_->currentData().toString();
    const QString keyword = editKeyword_->text().trimmed();

    QVector<LogFileInfo> files = listLogFiles(mw_->paths().logsDir());
    QStringList paths;
    qint64 totalSize = 0;
    for (const LogFileInfo& info : files) {
        totalSize += info.size;
        if (category != QLatin1String(kCategoryAll) && info.category != category) continue;
        paths << info.path;
    }

    entries_ = readEntries(paths, kLogsReadLimit, levelsFor(levelKey), keyword);
    totalCount_ = entries_.size();
    totalPages_ = std::max(1, (totalCount_ + pageSize_ - 1) / pageSize_);
    if (page_ < 0) page_ = 0;
    if (page_ >= totalPages_) page_ = totalPages_ - 1;

    fillTable();

    QString categoryName = comboCategory_->currentText();
    if (categoryName.isEmpty()) categoryName = QStringLiteral("全部");
    if (files.isEmpty()) {
        labelSummary_->setText(QStringLiteral("「%1」共 %2 条（日志目录为空：%3）")
                                   .arg(categoryName)
                                   .arg(totalCount_)
                                   .arg(mw_->paths().logsDir()));
    } else {
        labelSummary_->setText(QStringLiteral("「%1」共 %2 条（共 %3 个日志文件，%4 KB，目录 %5）")
                                   .arg(categoryName)
                                   .arg(totalCount_)
                                   .arg(files.size())
                                   .arg(double(totalSize) / 1024.0, 0, 'f', 1)
                                   .arg(mw_->paths().logsDir()));
    }

    updatePager();
    table_->verticalScrollBar()->setValue(
        qMin(scroll, qMax(table_->rowCount() - 1, 0)));
}

void LogsPage::fillTable() {
    const int offset = page_ * pageSize_;
    const int count = qMax(0, qMin(pageSize_, totalCount_ - offset));

    table_->setRowCount(count);
    fitColumns(table_, {0.85, 0.5, 1.0, 4.2}, 52);
    for (int row = 0; row < count; ++row) {
        const LogEntry& entry = entries_.at(offset + row);
        const QStringList cells = {entry.time, levelLabel(entry.level), entry.source,
                                   entry.message};
        for (int column = 0; column < cells.size(); ++column) {
            auto* item = new QTableWidgetItem(cells.at(column));
            item->setToolTip(cells.at(column));
            if (column == 1)
                item->setForeground(QBrush(QColor(levelColor(entry.level))));
            else if (column == 2 && entry.source == QLatin1String("detect"))
                item->setForeground(QBrush(QColor(QStringLiteral("#409eff"))));
            table_->setItem(row, column, item);
        }
    }
}

void LogsPage::setStatus(const QString& text) {
    if (labelStatus_ != nullptr) labelStatus_->setText(text);
}


void LogsPage::updatePager() {
    if (labelPage_ != nullptr) {
        labelPage_->setText(QStringLiteral("第 %1 / %2 页").arg(page_ + 1).arg(totalPages_));
    }
    const bool canPrev = page_ > 0;
    const bool canNext = page_ + 1 < totalPages_;
    if (buttonFirst_ != nullptr) buttonFirst_->setEnabled(canPrev);
    if (buttonPrev_ != nullptr) buttonPrev_->setEnabled(canPrev);
    if (buttonNext_ != nullptr) buttonNext_->setEnabled(canNext);
    if (buttonLast_ != nullptr) buttonLast_->setEnabled(canNext);
}

void LogsPage::onFirstPage() {
    if (page_ == 0) return;
    page_ = 0;
    fillTable();
    updatePager();
    table_->verticalScrollBar()->setValue(0);
}

void LogsPage::onPrevPage() {
    if (page_ <= 0) return;
    --page_;
    fillTable();
    updatePager();
    table_->verticalScrollBar()->setValue(0);
}

void LogsPage::onNextPage() {
    if (page_ + 1 >= totalPages_) return;
    ++page_;
    fillTable();
    updatePager();
    table_->verticalScrollBar()->setValue(0);
}

void LogsPage::onLastPage() {
    if (page_ + 1 >= totalPages_) return;
    page_ = totalPages_ - 1;
    fillTable();
    updatePager();
    table_->verticalScrollBar()->setValue(0);
}

void LogsPage::onPageSizeChanged(int  ) {
    if (comboPageSize_ == nullptr) return;
    pageSize_ = comboPageSize_->currentData().toInt();
    if (pageSize_ <= 0) pageSize_ = 200;
    page_ = 0;
    reload();
}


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
    QApplication::clipboard()->setText(parts.join(QStringLiteral(" | ")));
    setStatus(QStringLiteral("已复制到剪贴板"));
}

void LogsPage::openDir() {
    const QString directory = mw_->paths().logsDir();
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
    if (confirmYesNo(this, QStringLiteral("确认清空"), question) !=
        QMessageBox::StandardButton::Yes)
        return;

    const int cleared = clearLogs(directory);
    Logger::instance().app(QStringLiteral("INFO"), QString::fromLatin1(kLogger),
                           QStringLiteral("用户在界面上清空了日志（%1 个文件）").arg(cleared));
    reload();
    setStatus(QStringLiteral("已清空 %1 个日志文件").arg(cleared));
}

}
