#include "ui/pages/history_page.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextStream>
#include <QVBoxLayout>

#include "app/logging.h"
#include "app/paths.h"
#include "db/database.h"
#include "db/repository.h"
#include "ui/main_window.h"
#include "ui/table_utils.h"

namespace weld {
namespace {

constexpr const char* kLogger = "weldinspector.ui.history";

/// 筛选下拉的选项：(显示名, 传给 Repository 的 status)。
///
/// 「已完成」在库里是两个状态（completed / reviewed），Python 版用哨兵值
/// "finished" 让 Repository 去展开 —— 这里保持同样的约定。
struct StatusFilter {
    const char* label;
    const char* value;
};

constexpr StatusFilter kStatusFilters[] = {
    {"全部", ""},
    {"已完成", "finished"},
    {"已复核", "reviewed"},
    {"失败", "failed"},
    {"待处理", "pending"},
};

/// CSV 转义：含逗号 / 引号 / 换行时用双引号包起来，内部引号翻倍。
QString csvField(const QString& value) {
    if (!value.contains(QLatin1Char(',')) && !value.contains(QLatin1Char('"')) &&
        !value.contains(QLatin1Char('\n')))
        return value;
    QString escaped = value;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QStringLiteral("\"%1\"").arg(escaped);
}

}  // namespace

HistoryPage::HistoryPage(MainWindow* mainWindow)
    : QWidget(mainWindow), mw_(mainWindow) {
    db_ = &mw_->db();
    repo_ = &mw_->repo();
    buildUi();
}

void HistoryPage::buildUi() {
    auto* root = new QVBoxLayout(this);

    // ---- 筛选条 ----
    auto* filterRow = new QHBoxLayout();
    filterRow->addWidget(new QLabel(QStringLiteral("状态"), this));

    comboStatus_ = new QComboBox(this);
    for (const StatusFilter& filter : kStatusFilters)
        comboStatus_->addItem(QString::fromUtf8(filter.label),
                              QString::fromUtf8(filter.value));
    connect(comboStatus_, &QComboBox::currentIndexChanged, this,
            &HistoryPage::onStatusChanged);
    filterRow->addWidget(comboStatus_);

    editKeyword_ = new QLineEdit(this);
    editKeyword_->setPlaceholderText(QStringLiteral("文件名关键字"));
    editKeyword_->setClearButtonEnabled(true);
    filterRow->addWidget(editKeyword_, 1);

    auto* buttonQuery = new QPushButton(QStringLiteral("查询"), this);
    connect(buttonQuery, &QPushButton::clicked, this, &HistoryPage::onQuery);
    filterRow->addWidget(buttonQuery);

    auto* buttonReset = new QPushButton(QStringLiteral("重置"), this);
    connect(buttonReset, &QPushButton::clicked, this, &HistoryPage::onReset);
    filterRow->addWidget(buttonReset);

    checkIncludeDeleted_ = new QCheckBox(QStringLiteral("含已删除"), this);
    connect(checkIncludeDeleted_, &QCheckBox::toggled, this, &HistoryPage::onIncludeToggled);
    filterRow->addWidget(checkIncludeDeleted_);
    root->addLayout(filterRow);

    // ---- 表格 ----
    table_ = new QTableWidget(0, 8, this);
    table_->setHorizontalHeaderLabels({QStringLiteral("影像ID"), QStringLiteral("文件名"),
                                       QStringLiteral("状态"), QStringLiteral("来源"),
                                       QStringLiteral("尺寸"), QStringLiteral("上传时间"),
                                       QStringLiteral("缺陷数"), QStringLiteral("结论")});
    table_->verticalHeader()->setVisible(false);
    table_->setSelectionBehavior(QAbstractItemView::SelectionBehavior::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SelectionMode::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::EditTrigger::NoEditTriggers);
    table_->setSortingEnabled(true);
    connect(table_, &QTableWidget::cellDoubleClicked, this, &HistoryPage::onRowDoubleClicked);
    root->addWidget(table_, 1);

    labelSummary_ = new QLabel(QString(), this);
    labelSummary_->setStyleSheet(QStringLiteral("color:#606266;padding:4px;"));
    root->addWidget(labelSummary_);

    // ---- 操作条 ----
    auto* actionRow = new QHBoxLayout();
    buttonReview_ = new QPushButton(QStringLiteral("人工复核"), this);
    buttonDelete_ = new QPushButton(QStringLiteral("软删除"), this);
    buttonRestore_ = new QPushButton(QStringLiteral("恢复"), this);
    auto* buttonCsv = new QPushButton(QStringLiteral("导出 CSV"), this);

    connect(buttonReview_, &QPushButton::clicked, this, &HistoryPage::onGotoReview);
    connect(buttonDelete_, &QPushButton::clicked, this, &HistoryPage::onSoftDelete);
    connect(buttonRestore_, &QPushButton::clicked, this, &HistoryPage::onRestore);
    connect(buttonCsv, &QPushButton::clicked, this, &HistoryPage::onExportCsv);

    actionRow->addWidget(buttonReview_);
    actionRow->addWidget(buttonDelete_);
    actionRow->addWidget(buttonRestore_);
    actionRow->addStretch(1);
    actionRow->addWidget(buttonCsv);
    root->addLayout(actionRow);

    refresh();
}

void HistoryPage::onStatusChanged(int /*index*/) { applyFilters(); }

void HistoryPage::onIncludeToggled(bool /*checked*/) { applyFilters(); }

void HistoryPage::onQuery() { applyFilters(); }

void HistoryPage::onReset() {
    comboStatus_->setCurrentIndex(0);
    editKeyword_->clear();
    checkIncludeDeleted_->setChecked(false);
    applyFilters();
}

void HistoryPage::refresh() { applyFilters(); }

void HistoryPage::applyFilters() {
    const QString status = comboStatus_->currentData().toString();
    const QString keyword = editKeyword_->text().trimmed();
    const bool includeDeleted = checkIncludeDeleted_->isChecked();

    // 一次取够：历史任务没有分页控件，超过 2000 条时给出提示而不是静默截断。
    const QVector<QVariantMap> images =
        repo_->listImages(status, keyword, includeDeleted, 2000, 0);

    table_->setSortingEnabled(false);  // 重填期间关排序，否则行会乱跳
    table_->setRowCount(images.size());
    rowImageIds_.clear();
    rowImageIds_.reserve(images.size());

    for (int row = 0; row < images.size(); ++row) {
        const QVariantMap& record = images.at(row);
        const qint64 imageId = record.value(QStringLiteral("image_id")).toLongLong();
        rowImageIds_.append(imageId);

        const QString detectStatus = record.value(QStringLiteral("detect_status")).toString();
        auto makeItem = [](const QString& text, const QString& color = QString()) {
            auto* item = new QTableWidgetItem(text);
            if (!color.isEmpty()) item->setForeground(QBrush(QColor(color)));
            return item;
        };

        table_->setItem(row, 0, makeItem(QString::number(imageId)));
        table_->setItem(row, 1, makeItem(record.value(QStringLiteral("file_name")).toString()));

        // 状态带色：一眼能看出哪些失败了。
        QString color;
        if (detectStatus == QStringLiteral("completed"))
            color = QStringLiteral("#67c23a");
        else if (detectStatus == QStringLiteral("reviewed"))
            color = QStringLiteral("#409eff");
        else if (detectStatus == QStringLiteral("failed"))
            color = QStringLiteral("#f56c6c");
        else if (detectStatus == QStringLiteral("detecting"))
            color = QStringLiteral("#e6a23c");
        table_->setItem(row, 2,
                        makeItem(statusLabel(detectStatus), color));

        table_->setItem(row, 3, makeItem(record.value(QStringLiteral("source_type")).toString()));

        const QVariant width = record.value(QStringLiteral("width"));
        const QVariant height = record.value(QStringLiteral("height"));
        table_->setItem(
            row, 4,
            makeItem(width.isValid() && height.isValid()
                         ? QStringLiteral("%1×%2").arg(width.toInt()).arg(height.toInt())
                         : QStringLiteral("-")));

        table_->setItem(row, 5, makeItem(record.value(QStringLiteral("created_at")).toString()));
        table_->setItem(row, 6,
                        makeItem(QString::number(record.value(QStringLiteral("defect_count")).toInt())));

        const QString grade = record.value(QStringLiteral("quality_grade")).toString();
        table_->setItem(row, 7,
                        makeItem(grade.isEmpty() ? QStringLiteral("-") : grade,
                                 grade == QStringLiteral("合格")
                                     ? QStringLiteral("#67c23a")
                                     : (grade.isEmpty() ? QString()
                                                        : QStringLiteral("#f56c6c"))));

        // 已软删的行整体淡化，避免和有效记录混在一起。
        if (!record.value(QStringLiteral("deleted_at")).toString().isEmpty()) {
            for (int column = 0; column < table_->columnCount(); ++column) {
                if (auto* item = table_->item(row, column)) {
                    QFont font = item->font();
                    font.setStrikeOut(true);
                    item->setFont(font);
                    item->setForeground(QBrush(QColor(QStringLiteral("#c0c4cc"))));
                }
            }
        }
    }

    fitColumns(table_, {0.7, 2.4, 0.9, 1.0, 1.0, 1.5, 0.8, 0.8}, 60);
    table_->setSortingEnabled(true);

    labelSummary_->setText(QStringLiteral("共 %1 条（最多显示 2000 条）").arg(images.size()));
}

void HistoryPage::onRowDoubleClicked(int row, int /*column*/) {
    if (row < 0 || row >= rowImageIds_.size()) return;
    mw_->gotoReviewImage(rowImageIds_.at(row));
}

void HistoryPage::onGotoReview() {
    const int row = table_->currentRow();
    if (row < 0 || row >= rowImageIds_.size()) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择一条记录。"));
        return;
    }
    mw_->gotoReviewImage(rowImageIds_.at(row));
}

void HistoryPage::onSoftDelete() {
    const int row = table_->currentRow();
    if (row < 0 || row >= rowImageIds_.size()) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择一条记录。"));
        return;
    }
    const qint64 imageId = rowImageIds_.at(row);
    if (QMessageBox::question(this, QStringLiteral("确认软删除"),
                              QStringLiteral("删除该影像？它名下的有效缺陷会一并标记为已删除，"
                                             "文件仍保留在磁盘上。")) !=
        QMessageBox::StandardButton::Yes)
        return;

    repo_->softDeleteImage(imageId);
    Logger::instance().app(QStringLiteral("INFO"), QLatin1String(kLogger),
                           QStringLiteral("软删除影像 image_id=%1").arg(imageId));
    applyFilters();
}

void HistoryPage::onRestore() {
    const int row = table_->currentRow();
    if (row < 0 || row >= rowImageIds_.size()) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择一条记录。"));
        return;
    }
    const qint64 imageId = rowImageIds_.at(row);
    repo_->restoreImage(imageId);
    Logger::instance().app(QStringLiteral("INFO"), QLatin1String(kLogger),
                           QStringLiteral("恢复影像 image_id=%1").arg(imageId));
    applyFilters();
}

void HistoryPage::onExportCsv() {
    const QString status = comboStatus_->currentData().toString();
    const QString keyword = editKeyword_->text().trimmed();
    const bool includeDeleted = checkIncludeDeleted_->isChecked();
    const QVector<QVariantMap> images =
        repo_->listImages(status, keyword, includeDeleted, 2000, 0);
    if (images.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("当前筛选没有记录。"));
        return;
    }

    QDir().mkpath(mw_->paths().exportsDir());
    const QString suggested =
        mw_->paths().exportsDir() + QStringLiteral("/history.csv");
    const QString path =
        QFileDialog::getSaveFileName(this, QStringLiteral("导出 CSV"), suggested,
                                     QStringLiteral("CSV (*.csv)"));
    if (path.isEmpty()) return;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::critical(this, QStringLiteral("导出失败"), file.errorString());
        return;
    }
    QTextStream stream(&file);
    // ⚠️ UTF-8 BOM 必写：Excel 不认无 BOM 的 UTF-8，中文表头会变乱码。
    stream.setEncoding(QStringConverter::Utf8);
    file.write("\xEF\xBB\xBF", 3);

    stream << QStringLiteral("影像ID,文件名,状态,来源,尺寸,上传时间,缺陷数,结论,操作人,备注\n");
    for (const QVariantMap& record : images) {
        const QString width = record.value(QStringLiteral("width")).toString();
        const QString height = record.value(QStringLiteral("height")).toString();
        const QString size =
            width.isEmpty() || height.isEmpty()
                ? QString()
                : QStringLiteral("%1×%2").arg(width, height);
        const QStringList fields = {
            record.value(QStringLiteral("image_id")).toString(),
            record.value(QStringLiteral("file_name")).toString(),
            statusLabel(record.value(QStringLiteral("detect_status")).toString()),
            record.value(QStringLiteral("source_type")).toString(),
            size,
            record.value(QStringLiteral("created_at")).toString(),
            record.value(QStringLiteral("defect_count")).toString(),
            record.value(QStringLiteral("quality_grade")).toString(),
            record.value(QStringLiteral("operator")).toString(),
            record.value(QStringLiteral("remark")).toString(),
        };
        QStringList quoted;
        quoted.reserve(fields.size());
        for (const QString& field : fields) quoted << csvField(field);
        stream << quoted.join(QLatin1Char(',')) << Qt::endl;
    }
    file.close();

    Logger::instance().app(QStringLiteral("INFO"), QLatin1String(kLogger),
                           QStringLiteral("导出 CSV %1 记录=%2").arg(path).arg(images.size()));
}

}  // namespace weld