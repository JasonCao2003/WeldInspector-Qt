#include "ui/pages/history_page.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextStream>
#include <QVBoxLayout>

#include "app/logging.h"
#include "app/paths.h"
#include "core/labelme_json.h"
#include "db/database.h"
#include "db/repository.h"
#include "dr/core/WindowLevelLut.h"
#include "dr/io/ImageExporter.h"
#include "dr/io/RawDecoder.h"
#include "dr/model/DefectOverlay.h"
#include "ui/export_options_dialog.h"
#include "ui/infer_palette.h"
#include "ui/main_window.h"
#include "ui/review/DefectFields.h"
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

/// 表格某行的影像 ID。**从第 0 列的 UserRole 读**，不靠行序 ——
/// 表格开着排序，行序与查询顺序不一致。
qint64 imageIdAt(const QTableWidget* table, int row) {
    if (table == nullptr || row < 0) return 0;
    const QTableWidgetItem* item = table->item(row, 0);
    return item != nullptr ? item->data(Qt::UserRole).toLongLong() : 0;
}

/// DB 缺陷行 → 画布叠加框（批量导出渲染用）。
dr::DefectOverlay overlayFromRow(const QVariantMap& defect) {
    const DefectBox box = defectBox(defect);
    dr::DefectOverlay overlay;
    overlay.cornerA = QPointF(box.xMin, box.yMin);
    overlay.cornerB = QPointF(box.xMax, box.yMax);
    overlay.label = defectClassName(defect);
    overlay.color = QColor(colorForLabel(optIdField(defect, "class_id"), overlay.label));
    overlay.overLimit = optBoolField(defect, "is_over_limit").value_or(false);
    return overlay;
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
    // 多选：Ctrl / Cmd 点选、Shift 连选 —— 用于批量软删除 / 恢复。
    table_->setSelectionMode(QAbstractItemView::SelectionMode::ExtendedSelection);
    table_->setEditTriggers(QAbstractItemView::EditTrigger::NoEditTriggers);
    table_->setSortingEnabled(true);
    connect(table_, &QTableWidget::cellDoubleClicked, this, &HistoryPage::onRowDoubleClicked);
    root->addWidget(table_, 1);

    labelSummary_ = new QLabel(QString(), this);
    labelSummary_->setStyleSheet(QStringLiteral("color:#606266;padding:4px;"));
    root->addWidget(labelSummary_);

    // ---- 分页器 ----
    auto* pagerRow = new QHBoxLayout();
    pagerRow->addWidget(new QLabel(QStringLiteral("每页"), this));
    comboPageSize_ = new QComboBox(this);
    comboPageSize_->setObjectName(QStringLiteral("historyPageSize"));
    for (int size : {10, 50, 100, 200, 500})
        comboPageSize_->addItem(QString::number(size), size);
    comboPageSize_->setCurrentIndex(2);  ///< 默认 100
    connect(comboPageSize_, &QComboBox::currentIndexChanged, this,
            &HistoryPage::onPageSizeChanged);
    pagerRow->addWidget(comboPageSize_);
    pagerRow->addStretch(1);

    buttonFirst_ = new QPushButton(QStringLiteral("首页"), this);
    buttonFirst_->setObjectName(QStringLiteral("historyFirst"));
    buttonPrev_ = new QPushButton(QStringLiteral("上一页"), this);
    buttonPrev_->setObjectName(QStringLiteral("historyPrev"));
    labelPage_ = new QLabel(this);
    labelPage_->setObjectName(QStringLiteral("historyPageLabel"));
    labelPage_->setMinimumWidth(96);
    labelPage_->setAlignment(Qt::AlignCenter);
    buttonNext_ = new QPushButton(QStringLiteral("下一页"), this);
    buttonNext_->setObjectName(QStringLiteral("historyNext"));
    buttonLast_ = new QPushButton(QStringLiteral("末页"), this);
    buttonLast_->setObjectName(QStringLiteral("historyLast"));
    connect(buttonFirst_, &QPushButton::clicked, this, &HistoryPage::onFirstPage);
    connect(buttonPrev_, &QPushButton::clicked, this, &HistoryPage::onPrevPage);
    connect(buttonNext_, &QPushButton::clicked, this, &HistoryPage::onNextPage);
    connect(buttonLast_, &QPushButton::clicked, this, &HistoryPage::onLastPage);
    pagerRow->addWidget(buttonFirst_);
    pagerRow->addWidget(buttonPrev_);
    pagerRow->addWidget(labelPage_);
    pagerRow->addWidget(buttonNext_);
    pagerRow->addWidget(buttonLast_);
    root->addLayout(pagerRow);

    // ---- 操作条 ----
    auto* actionRow = new QHBoxLayout();
    buttonReview_ = new QPushButton(QStringLiteral("人工复核"), this);
    buttonDelete_ = new QPushButton(QStringLiteral("软删除选中"), this);
    buttonDelete_->setToolTip(QStringLiteral("软删除选中的影像（Ctrl / Shift 可多选）；"
                                             "缺陷一并标记删除，文件保留"));
    buttonRestore_ = new QPushButton(QStringLiteral("恢复选中"), this);
    buttonRestore_->setToolTip(QStringLiteral("恢复选中的已删除影像"));
    auto* buttonExportBatch = new QPushButton(QStringLiteral("批量导出（图 + JSON）"), this);
    buttonExportBatch->setToolTip(QStringLiteral(
        "把选中（未选则当前筛选全部）影像导出为「图片 + 同名评定 JSON」到一个目录"));
    auto* buttonCsv = new QPushButton(QStringLiteral("导出 CSV"), this);

    connect(buttonReview_, &QPushButton::clicked, this, &HistoryPage::onGotoReview);
    connect(buttonDelete_, &QPushButton::clicked, this, &HistoryPage::onSoftDelete);
    connect(buttonRestore_, &QPushButton::clicked, this, &HistoryPage::onRestore);
    connect(buttonExportBatch, &QPushButton::clicked, this, &HistoryPage::onExportBatch);
    connect(buttonCsv, &QPushButton::clicked, this, &HistoryPage::onExportCsv);

    actionRow->addWidget(buttonReview_);
    actionRow->addWidget(buttonDelete_);
    actionRow->addWidget(buttonRestore_);
    actionRow->addStretch(1);
    actionRow->addWidget(buttonExportBatch);
    actionRow->addWidget(buttonCsv);
    root->addLayout(actionRow);

    refresh();
}

void HistoryPage::onStatusChanged(int /*index*/) {
    page_ = 0;
    applyFilters();
}

void HistoryPage::onIncludeToggled(bool /*checked*/) {
    page_ = 0;
    applyFilters();
}

void HistoryPage::onQuery() {
    page_ = 0;
    applyFilters();
}

void HistoryPage::onReset() {
    comboStatus_->setCurrentIndex(0);
    editKeyword_->clear();
    checkIncludeDeleted_->setChecked(false);
    page_ = 0;
    applyFilters();
}

void HistoryPage::refresh() {
    page_ = 0;
    applyFilters();
}

void HistoryPage::applyFilters() {
    const QString status = comboStatus_->currentData().toString();
    const QString keyword = editKeyword_->text().trimmed();
    const bool includeDeleted = checkIncludeDeleted_->isChecked();

    // 分页：先数总数，再取当前页（limit/offset）。
    totalCount_ = repo_->countImages(status, keyword, includeDeleted);
    totalPages_ = std::max(1, (totalCount_ + pageSize_ - 1) / pageSize_);
    if (page_ < 0) page_ = 0;
    if (page_ >= totalPages_) page_ = totalPages_ - 1;
    const int offset = page_ * pageSize_;

    const QVector<QVariantMap> images =
        repo_->listImages(status, keyword, includeDeleted, pageSize_, offset);

    table_->setSortingEnabled(false);  // 重填期间关排序，否则行会乱跳
    table_->setRowCount(images.size());

    for (int row = 0; row < images.size(); ++row) {
        const QVariantMap& record = images.at(row);
        const qint64 imageId = record.value(QStringLiteral("image_id")).toLongLong();

        const QString detectStatus = record.value(QStringLiteral("detect_status")).toString();
        auto makeItem = [](const QString& text, const QString& color = QString()) {
            auto* item = new QTableWidgetItem(text);
            if (!color.isEmpty()) item->setForeground(QBrush(QColor(color)));
            return item;
        };

        // ⚠️ image_id 存进第 0 列的 UserRole。表格开着排序，排序后行序与
        //    查询顺序不再一致 —— 靠下标取 id 会取错行（旧代码就有这个坑）。
        auto* idItem = makeItem(QString::number(imageId));
        idItem->setData(Qt::UserRole, imageId);
        table_->setItem(row, 0, idItem);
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

    labelSummary_->setText(QStringLiteral("共 %1 条").arg(totalCount_));
    updatePager();
}

void HistoryPage::updatePager() {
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

void HistoryPage::onFirstPage() {
    if (page_ == 0) return;
    page_ = 0;
    applyFilters();
}

void HistoryPage::onPrevPage() {
    if (page_ <= 0) return;
    --page_;
    applyFilters();
}

void HistoryPage::onNextPage() {
    if (page_ + 1 >= totalPages_) return;
    ++page_;
    applyFilters();
}

void HistoryPage::onLastPage() {
    if (page_ + 1 >= totalPages_) return;
    page_ = totalPages_ - 1;
    applyFilters();
}

void HistoryPage::onPageSizeChanged(int /*index*/) {
    if (comboPageSize_ == nullptr) return;
    pageSize_ = comboPageSize_->currentData().toInt();
    if (pageSize_ <= 0) pageSize_ = 100;
    page_ = 0;
    applyFilters();
}

void HistoryPage::onRowDoubleClicked(int row, int /*column*/) {
    const qint64 imageId = imageIdAt(table_, row);
    if (imageId > 0) mw_->gotoReviewImage(imageId);
}

QVector<qint64> HistoryPage::selectedImageIds() const {
    QVector<qint64> ids;
    if (table_ == nullptr) return ids;

    QModelIndexList rows;
    if (table_->selectionModel() != nullptr) {
        rows = table_->selectionModel()->selectedRows();
    }
    if (rows.isEmpty()) {
        const qint64 id = imageIdAt(table_, table_->currentRow());
        if (id > 0) ids.append(id);
        return ids;
    }
    for (const QModelIndex& index : rows) {
        const qint64 id = imageIdAt(table_, index.row());
        if (id > 0 && !ids.contains(id)) ids.append(id);
    }
    return ids;
}

void HistoryPage::onGotoReview() {
    const qint64 imageId = imageIdAt(table_, table_->currentRow());
    if (imageId <= 0) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择一条记录。"));
        return;
    }
    mw_->gotoReviewImage(imageId);
}

void HistoryPage::onSoftDelete() {
    const QVector<qint64> ids = selectedImageIds();
    if (ids.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择记录。"));
        return;
    }
    const QString message =
        ids.size() == 1
            ? QStringLiteral("删除该影像？它名下的有效缺陷会一并标记为已删除，"
                             "文件仍保留在磁盘上。")
            : QStringLiteral("删除选中的 %1 条影像？它们名下的有效缺陷会一并标记为"
                             "已删除，文件仍保留在磁盘上。")
                  .arg(ids.size());
    if (QMessageBox::question(this, QStringLiteral("确认软删除"), message) !=
        QMessageBox::StandardButton::Yes)
        return;

    int done = 0;
    try {
        for (qint64 imageId : ids) {
            repo_->softDeleteImage(imageId);
            ++done;
        }
    } catch (const std::exception& error) {
        QMessageBox::warning(this, QStringLiteral("删除失败"),
                             QString::fromUtf8(error.what()));
    }
    Logger::instance().app(QStringLiteral("INFO"), QLatin1String(kLogger),
                           QStringLiteral("软删除影像 %1 条").arg(done));
    applyFilters();
}

void HistoryPage::onRestore() {
    const QVector<qint64> ids = selectedImageIds();
    if (ids.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择记录。"));
        return;
    }
    int done = 0;
    try {
        for (qint64 imageId : ids) {
            repo_->restoreImage(imageId);
            ++done;
        }
    } catch (const std::exception& error) {
        QMessageBox::warning(this, QStringLiteral("恢复失败"),
                             QString::fromUtf8(error.what()));
    }
    Logger::instance().app(QStringLiteral("INFO"), QLatin1String(kLogger),
                           QStringLiteral("恢复影像 %1 条").arg(done));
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

void HistoryPage::onExportBatch() {
    // 选中优先；没选中则导当前筛选的全部。
    QVector<QVariantMap> records;
    const QVector<qint64> ids = selectedImageIds();
    if (!ids.isEmpty()) {
        for (qint64 imageId : ids) {
            const QVariantMap record = repo_->getImage(imageId);
            if (!record.isEmpty()) records.append(record);
        }
    } else {
        const QString status = comboStatus_->currentData().toString();
        const QString keyword = editKeyword_->text().trimmed();
        const bool includeDeleted = checkIncludeDeleted_->isChecked();
        records = repo_->listImages(status, keyword, includeDeleted, 1000000, 0);
    }
    if (records.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("没有可导出的记录。"));
        return;
    }

    const QString directory = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择批量导出目录"), mw_->paths().exportsDir(),
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (directory.isEmpty()) return;

    dr::io::ExportOptions options;
    options.format = dr::io::ExportFormat::kPng;
    options.burnOverlays = true;
    // 一次询问，应用到本批全部影像。
    if (!ExportOptionsDialog::ask(this, &options.burnOverlays, &options.burnText)) return;

    QProgressDialog progress(QStringLiteral("正在导出…"), QStringLiteral("取消"), 0,
                             records.size(), this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);

    int ok = 0;
    int failed = 0;
    QStringList errors;

    for (int i = 0; i < records.size(); ++i) {
        if (progress.wasCanceled()) break;
        progress.setValue(i);
        progress.setLabelText(QStringLiteral("正在导出 %1 / %2：%3")
                                  .arg(i + 1)
                                  .arg(records.size())
                                  .arg(records.at(i).value(QStringLiteral("file_name")).toString()));
        QCoreApplication::processEvents();

        const QVariantMap& record = records.at(i);
        const qint64 imageId = record.value(QStringLiteral("image_id")).toLongLong();
        const QString fileName = record.value(QStringLiteral("file_name")).toString();
        // 输出名带 image_id，避免不同目录下同名文件互相覆盖。
        const QString base = QStringLiteral("%1_%2")
                                 .arg(imageId)
                                 .arg(QFileInfo(fileName).completeBaseName());
        const QString outBase = QDir(directory).filePath(base);

        // 解码：优先原图；失败退回展示图（预览）。
        QString absolute = repo_->imageAbsPath(record, false);
        dr::io::RawImage raw = dr::io::decodeRaw(absolute);
        if (!raw.ok()) {
            const QString preview = repo_->imageAbsPath(record, true);
            if (!preview.isEmpty() && preview != absolute) raw = dr::io::decodeRaw(preview);
        }
        if (!raw.ok()) {
            ++failed;
            errors << QStringLiteral("%1：%2").arg(fileName, raw.error);
            continue;
        }

        // 用「默认窗宽窗位」渲染显示图（批量导出没有逐张的人工 W/L）。
        dr::WindowLevelLut lut;
        lut.setDefaultFromImage(raw.image);
        lut.rebuild(lut.defaultWindowWidth(), lut.defaultWindowLevel());

        const QVector<QVariantMap> defects = repo_->listDefects(imageId, false);
        QVector<dr::DefectOverlay> overlays;
        overlays.reserve(defects.size());
        for (const QVariantMap& defect : defects) overlays.append(overlayFromRow(defect));

        const QImage rendered = dr::io::renderDisplayImage(
            raw.image, lut, overlays, options.burnOverlays, /*selectedIndex=*/-1,
            options.burnText);

        // ⚠️ imagePath 写**实际导出的图**（base + 格式后缀），不是库里的
        //    原始文件名 —— 否则把这份 JSON 交给 labelme，它按 imagePath
        //    找不到图，标注就悬空了。
        const QJsonObject payload =
            buildLabelme(dr::io::exportImageFileName(outBase, options.format),
                         record.value(QStringLiteral("width")).toInt(),
                         record.value(QStringLiteral("height")).toInt(), defects, false);
        const QString jsonText =
            QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented));

        const dr::io::ExportResult result =
            dr::io::exportImageAndJson(outBase, options, rendered, jsonText);
        if (result.ok) {
            ++ok;
        } else {
            ++failed;
            errors << QStringLiteral("%1：%2").arg(fileName, result.error);
        }
    }
    progress.setValue(records.size());

    QString message = QStringLiteral("已导出 %1 张（图片 + 同名 JSON）到：\n%2")
                          .arg(ok)
                          .arg(directory);
    if (failed > 0) message += QStringLiteral("\n\n失败 %1 张").arg(failed);
    if (!errors.isEmpty()) message += QStringLiteral("\n\n%1").arg(errors.mid(0, 10).join(QStringLiteral("\n")));
    QMessageBox::information(this, QStringLiteral("批量导出"), message);

    Logger::instance().app(QStringLiteral("INFO"), QLatin1String(kLogger),
                           QStringLiteral("批量导出 目录=%1 成功=%2 失败=%3")
                               .arg(directory)
                               .arg(ok)
                               .arg(failed));
}

}  // namespace weld