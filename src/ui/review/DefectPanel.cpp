#include "ui/review/DefectPanel.h"

#include <QBrush>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QFont>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSlider>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QUndoCommand>
#include <QUndoStack>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

#include "app/config.h"
#include "app/logging.h"
#include "core/rules.h"
#include "db/database.h"
#include "db/repository.h"
#include "dr/core/Geometry.h"
#include "ui/infer_palette.h"
#include "ui/review/DefectEditDialog.h"
#include "ui/review/DefectFields.h"
#include "ui/table_utils.h"

namespace weld {
namespace {

constexpr const char* kLogger = "weldinspector.ui.defectpanel";

const QString kDeletedColor = QStringLiteral("#94A3B8");
const QVector<double> kColumnWeights = {2.2, 1.15, 0.7, 0.7, 0.85};

QStringList reviewStandards() {
    return {
        QStringLiteral("NB/T 47013.2-2015"), QStringLiteral("NB/T 47013.3-2015"),
        QStringLiteral("NB/T 47013.4-2015"), QStringLiteral("NB/T 47013.5-2015"),
        QStringLiteral("NB/T 47013.6-2015"), QStringLiteral("NB/T 47014-2015"),
        QStringLiteral("GB/T 3323.1-2019"), QStringLiteral("GB/T 3323.2-2019"),
        QStringLiteral("GB/T 3323.3-2019"), QStringLiteral("GB/T 3323.4-2019"),
        QStringLiteral("GB/T 3323.5-2019"), QStringLiteral("ASME V"),
        QStringLiteral("ISO 17636-2"),      QStringLiteral("JB/T 4730-1994"),
        QStringLiteral("TSG Z7001-2015"),
    };
}

QString sizeHintFor(const DefectBox& box, const dr::PixelSpacing* spacing) {
    if (spacing == nullptr || !spacing->isPhysicalValid()) return {};
    const QPointF topLeft(box.xMin, box.yMin);
    const QPointF bottomRight(box.xMax, box.yMax);
    const QSizeF size(qAbs(box.xMax - box.xMin), qAbs(box.yMax - box.yMin));
    bool lengthValid = false;
    const double widthMm = dr::Geometry::lengthMm(topLeft, bottomRight, *spacing, &lengthValid);
    const double areaMm2 = dr::Geometry::areaMm2(size, *spacing);
    if (!lengthValid || widthMm <= 0.0) return {};
    return QStringLiteral("%1mm / %2mm²").arg(widthMm, 0, 'f', 2).arg(areaMm2, 0, 'f', 2);
}

void setBoxFields(QVariantMap& row, const DefectBox& box) {
    row.insert(QStringLiteral("x_min"), box.xMin);
    row.insert(QStringLiteral("y_min"), box.yMin);
    row.insert(QStringLiteral("x_max"), box.xMax);
    row.insert(QStringLiteral("y_max"), box.yMax);
}

const QVariantMap* findById(const QVector<QVariantMap>& list, qint64 id) {
    for (const QVariantMap& row : list) {
        if (defectId(row) == id) return &row;
    }
    return nullptr;
}

/// 一次暂存改动的撤销命令：直接换回整个工作副本（缺陷数量很少，快照最省心）。
class SnapshotCommand : public QUndoCommand {
public:
    SnapshotCommand(DefectPanel* panel, QVector<QVariantMap> before, QVector<QVariantMap> after,
                    const QString& text)
        : panel_(panel), before_(std::move(before)), after_(std::move(after)) {
        setText(text);
    }
    void undo() override { panel_->applyStagedSnapshot(before_); }
    void redo() override { panel_->applyStagedSnapshot(after_); }

private:
    DefectPanel* panel_;
    QVector<QVariantMap> before_;
    QVector<QVariantMap> after_;
};

}  // namespace

// -- 构建 --------------------------------------------------------------------

DefectPanel::DefectPanel(QWidget* parent) : QWidget(parent) {
    undo_ = new QUndoStack(this);
    connect(undo_, &QUndoStack::indexChanged, this, &DefectPanel::onUndoStackChanged);
    buildUi();
}

DefectPanel::~DefectPanel() {
    // ⚠️ QUndoStack 析构会 clear() → indexChanged → 槽里碰已删控件，先断开。
    if (undo_ != nullptr) undo_->disconnect(this);
}

void DefectPanel::buildUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(6);

    labelStatus_ = new QLabel(QStringLiteral("请从「智能评片」或「历史任务」打开一张影像"), this);
    labelStatus_->setWordWrap(true);
    root->addWidget(labelStatus_);

    checkShowDeleted_ = new QCheckBox(QStringLiteral("显示已删除的缺陷"), this);
    checkShowDeleted_->setToolTip(
        QStringLiteral("软删的缺陷仍在库里。复查误检时要对照删掉了什么。"));
    connect(checkShowDeleted_, &QCheckBox::toggled, this, &DefectPanel::onShowDeletedToggled);
    root->addWidget(checkShowDeleted_);

    auto* filterRow = new QHBoxLayout;
    filterRow->setSpacing(4);
    filterRow->addWidget(new QLabel(QStringLiteral("类别过滤"), this));
    comboFilter_ = new QComboBox(this);
    comboFilter_->setToolTip(QStringLiteral("只看某一类缺陷（列表与图中叠加框同步）"));
    connect(comboFilter_, &QComboBox::currentIndexChanged, this, &DefectPanel::onFilterChanged);
    filterRow->addWidget(comboFilter_, 1);
    root->addLayout(filterRow);

    checkHideOverlays_ = new QCheckBox(QStringLiteral("隐藏叠加框（只看底图）"), this);
    connect(checkHideOverlays_, &QCheckBox::toggled, this, &DefectPanel::onHideOverlaysToggled);
    root->addWidget(checkHideOverlays_);

    // -- 缺陷列表 ----------------------------------------------------------
    auto* groupDefects = new QGroupBox(QStringLiteral("缺陷列表"), this);
    auto* defectsLayout = new QVBoxLayout(groupDefects);
    table_ = new QTableWidget(0, 5, groupDefects);
    table_->setHorizontalHeaderLabels({QStringLiteral("类别"), QStringLiteral("置信度"), QStringLiteral("等级"),
                                       QStringLiteral("超标"), QStringLiteral("来源")});
    table_->verticalHeader()->setVisible(false);
    table_->setSelectionBehavior(QAbstractItemView::SelectionBehavior::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SelectionMode::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::EditTrigger::NoEditTriggers);
    table_->setHorizontalScrollBarPolicy(Qt::ScrollBarPolicy::ScrollBarAlwaysOff);
    table_->setWordWrap(false);
    connect(table_, &QTableWidget::cellClicked, this, &DefectPanel::onRowClicked);
    connect(table_, &QTableWidget::cellDoubleClicked, this, &DefectPanel::onRowDoubleClicked);
    defectsLayout->addWidget(table_);

    auto* opsRow = new QHBoxLayout;
    opsRow->setSpacing(4);
    auto* buttonCalibrate = new QPushButton(QStringLiteral("间距标定"), groupDefects);
    buttonCalibrate->setToolTip(QStringLiteral("像素间距标定：在图上拉一条已知长度的"
                                               "参考线，换算 mm/px 并回算全部缺陷尺寸"));
    connect(buttonCalibrate, &QPushButton::clicked, this, &DefectPanel::onCalibrate);
    auto* buttonImport = new QPushButton(QStringLiteral("导入"), groupDefects);
    buttonImport->setToolTip(QStringLiteral("导入 labelme JSON 或评定文件里的缺陷"));
    connect(buttonImport, &QPushButton::clicked, this, &DefectPanel::onImport);
    opsRow->addWidget(buttonCalibrate);
    opsRow->addWidget(buttonImport);
    opsRow->addStretch(1);
    defectsLayout->addLayout(opsRow);

    root->addWidget(groupDefects, 1);

    // -- 确认修改 ----------------------------------------------------------
    auto* pendingRow = new QHBoxLayout;
    pendingRow->setSpacing(6);
    labelPending_ = new QLabel(this);
    labelPending_->setWordWrap(true);
    pendingRow->addWidget(labelPending_, 1);
    buttonConfirmChanges_ = new QPushButton(QStringLiteral("确认修改"), this);
    buttonConfirmChanges_->setObjectName(QStringLiteral("primaryButton"));
    buttonConfirmChanges_->setToolTip(
        QStringLiteral("把所有未确认的改动一次性写入数据库（确认后不能再撤销）"));
    connect(buttonConfirmChanges_, &QPushButton::clicked, this,
            &DefectPanel::onConfirmChanges);
    pendingRow->addWidget(buttonConfirmChanges_);
    root->addLayout(pendingRow);

    auto* opacityRow = new QHBoxLayout;
    opacityRow->setSpacing(4);
    opacityRow->addWidget(new QLabel(QStringLiteral("叠加透明度"), this));
    sliderOpacity_ = new QSlider(Qt::Horizontal, this);
    sliderOpacity_->setRange(10, 100);
    sliderOpacity_->setValue(100);
    sliderOpacity_->setToolTip(QStringLiteral("调低可看穿叠加框，看清底图细节"));
    connect(sliderOpacity_, &QSlider::valueChanged, this,
            [this](int value) { emit overlayOpacityChanged(value); });
    opacityRow->addWidget(sliderOpacity_, 1);
    root->addLayout(opacityRow);

    // -- 质量等级 ----------------------------------------------------------
    auto* groupGrade = new QGroupBox(QStringLiteral("质量等级"), this);
    auto* gradeForm = new QFormLayout(groupGrade);
    gradeForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    comboStandard_ = new QComboBox(groupGrade);
    comboStandard_->setEditable(true);
    comboStandard_->addItems(reviewStandards());
    comboStandard_->setToolTip(QStringLiteral("评片依据的标准"));
    gradeForm->addRow(QStringLiteral("评片标准"), comboStandard_);

    comboGrade_ = new QComboBox(groupGrade);
    for (const QString& grade : allGrades()) {
        comboGrade_->addItem(gradeDisplayName(grade), grade);
    }
    gradeForm->addRow(QStringLiteral("评定结论"), comboGrade_);

    labelGradeSuggest_ = new QLabel(groupGrade);
    labelGradeSuggest_->setWordWrap(true);
    gradeForm->addRow(QStringLiteral("规则建议"), labelGradeSuggest_);

    auto* buttonConfirm = new QPushButton(QStringLiteral("确认评定"), groupGrade);
    buttonConfirm->setObjectName(QStringLiteral("primaryButton"));
    connect(buttonConfirm, &QPushButton::clicked, this, &DefectPanel::onConfirmReview);
    gradeForm->addRow(buttonConfirm);

    root->addWidget(groupGrade);

    // 初始没有未确认改动。
    refreshTable();
}

void DefectPanel::setDataLayer(Database* db, Repository* repo) {
    db_ = db;
    repo_ = repo;

    const bool ready = db_ != nullptr && repo_ != nullptr;
    for (QWidget* widget : findChildren<QWidget*>()) {
        if (widget == this) continue;
        if (qobject_cast<QTableWidget*>(widget) != nullptr) continue;
        widget->setEnabled(ready);
    }
    table_->setEnabled(ready);

    if (ready) {
        checkShowDeleted_->setChecked(
            db_->getSetting(QString::fromLatin1(kKeyReviewShowDeleted), false).toBool());
        reloadFilter();
    }
}

// -- 数据 --------------------------------------------------------------------

void DefectPanel::setImage(const QVariantMap& record, const QVector<QVariantMap>& defects) {
    record_ = record;
    defects_ = defects;
    committed_ = defects;  ///< 基线 = 刚载入的库状态
    nextTempId_ = -1;
    selected_ = -1;
    imageId_ = record.value(QStringLiteral("image_id")).toLongLong();

    classFilter_.clear();
    reloadFilter();

    undo_->clear();  ///< 换图清空撤销栈（也触发一次 onUndoStackChanged 刷新）
    refreshTable();
    loadGrade(record);
    updateGradeSuggestion();
    emitPendingChanged();
    emit selectionChanged(-1);
}

void DefectPanel::clear() {
    imageId_ = 0;
    record_.clear();
    defects_.clear();
    committed_.clear();
    rows_.clear();
    selected_ = -1;
    nextTempId_ = -1;
    quarterTurns_ = 0;
    flipHorizontal_ = false;
    flipVertical_ = false;
    sourceWidth_ = 0;
    sourceHeight_ = 0;
    undo_->clear();
    table_->setRowCount(0);
    labelStatus_->setText(QStringLiteral("请从「智能评片」或「历史任务」打开一张影像"));
    labelGradeSuggest_->clear();
    emitPendingChanged();
    emit selectionChanged(-1);
}

void DefectPanel::reloadDefects() {
    // 从库重拉，重置暂存基线（导入等「整批落库」后的刷新用）。
    if (repo_ == nullptr || imageId_ <= 0) return;
    committed_ = repo_->listDefects(imageId_, true);
    defects_ = committed_;
    if (selected_ >= defects_.size()) selected_ = -1;
    undo_->clear();
    refreshTable();
    emit defectsChanged();
    emitPendingChanged();
}

void DefectPanel::reloadFilter() {
    if (comboFilter_ == nullptr) return;
    const QSignalBlocker blocker(comboFilter_);
    comboFilter_->clear();
    comboFilter_->addItem(QStringLiteral("全部类别"), QString());
    if (repo_ != nullptr) {
        try {
            for (const QVariantMap& row : repo_->listDefectClasses()) {
                const QString name = row.value(QStringLiteral("name")).toString();
                if (!name.isEmpty()) comboFilter_->addItem(name, name);
            }
        } catch (const std::exception& error) {
            Logger::instance().app(QStringLiteral("WARNING"), QString::fromLatin1(kLogger),
                                   QStringLiteral("读取缺陷类别失败：%1")
                                       .arg(QString::fromUtf8(error.what())));
        }
    }
    const int index = comboFilter_->findData(classFilter_);
    comboFilter_->setCurrentIndex(index >= 0 ? index : 0);
    if (index < 0) classFilter_.clear();
}

void DefectPanel::refreshTable() {
    rows_.clear();
    const bool showDeleted = checkShowDeleted_ != nullptr && checkShowDeleted_->isChecked();
    for (int i = 0; i < defects_.size(); ++i) {
        const QVariantMap& defect = defects_.at(i);
        if (!classFilter_.isEmpty() && defectClassName(defect) != classFilter_) continue;
        // 未勾「显示已删除」时，已删除（含暂存软删）的不进表。
        if (!showDeleted && defectDeleted(defect)) continue;
        rows_.append(i);
    }

    table_->setRowCount(rows_.size());
    if (!rows_.isEmpty()) fitColumns(table_, kColumnWeights, 56);

    int active = 0;
    for (int row = 0; row < rows_.size(); ++row) {
        const QVariantMap& defect = defects_.at(rows_.at(row));
        const QString className = defectClassName(defect);
        const bool deleted = defectDeleted(defect);
        if (!deleted) ++active;

        const auto setCell = [this, deleted](int r, int column, const QString& text,
                                             const QString& color) {
            auto* item = new QTableWidgetItem(text);
            if (deleted) {
                QFont font = item->font();
                font.setStrikeOut(true);
                item->setFont(font);
                item->setForeground(QBrush(QColor(kDeletedColor)));
            } else if (!color.isEmpty()) {
                item->setForeground(QBrush(QColor(color)));
            }
            item->setToolTip(text);
            table_->setItem(r, column, item);
        };

        setCell(row, 0, className, colorForLabel(optIdField(defect, "class_id"), className));

        const QVariant confidence = defect.value(QStringLiteral("confidence"));
        setCell(row, 1,
                confidence.isValid() && !confidence.isNull()
                    ? QStringLiteral("%1%").arg(confidence.toDouble() * 100.0, 0, 'f', 1)
                    : QStringLiteral("-"),
                QString());

        const std::optional<int> level = optIntField(defect, "severity_level");
        setCell(row, 2,
                level.has_value() ? QStringLiteral("%1级").arg(*level) : QStringLiteral("-"),
                QString());

        const std::optional<bool> overLimit = optBoolField(defect, "is_over_limit");
        setCell(row, 3,
                overLimit.has_value()
                    ? (overLimit.value() ? QStringLiteral("是") : QStringLiteral("否"))
                    : QStringLiteral("-"),
                overLimit.value_or(false) ? QStringLiteral("#EF4444") : QString());

        const QString source = defect.value(QStringLiteral("source")).toString();
        QString sourceColor;
        if (source == QLatin1String(SOURCE_MANUAL)) {
            sourceColor = QStringLiteral("#3B82F6");
        } else if (source == QLatin1String(SOURCE_REVIEW)) {
            sourceColor = QStringLiteral("#8B5CF6");
        }
        setCell(row, 4, sourceLabel(source), sourceColor);
    }

    if (selected_ >= 0) {
        const int selectedRow = rows_.indexOf(selected_);
        table_->blockSignals(true);
        table_->setCurrentCell(selectedRow >= 0 ? selectedRow : -1, 0);
        table_->blockSignals(false);
    }

    // 未确认状态提示 + 按钮可用性。
    const bool pending = hasPendingChanges();
    if (labelPending_ != nullptr) {
        labelPending_->setText(pending ? QStringLiteral("<b style='color:#e6a23c'>有未确认的修改</b>")
                                       : QStringLiteral("已与数据库一致"));
    }
    if (buttonConfirmChanges_ != nullptr) buttonConfirmChanges_->setEnabled(pending);

    const QVariant calibrated = record_.value(QStringLiteral("pixel_size_mm"));
    const bool calibratedOk = calibrated.isValid() && !calibrated.isNull() &&
                              calibrated.toDouble() > 0.0;
    labelStatus_->setText(
        QStringLiteral("%1　有效缺陷：%2　标定：%3")
            .arg(record_.value(QStringLiteral("file_name")).toString())
            .arg(active)
            .arg(calibratedOk ? QStringLiteral("%1 mm/px").arg(calibrated.toDouble(), 0, 'f', 6)
                              : QStringLiteral("未标定（尺寸与黑度不可信）")));
}

QVector<dr::DefectOverlay> DefectPanel::toOverlays(const dr::PixelSpacing* spacing) const {
    QVector<dr::DefectOverlay> overlays;
    overlays.reserve(defects_.size());

    for (int index = 0; index < defects_.size(); ++index) {
        const QVariantMap& defect = defects_.at(index);
        const DefectBox box = defectBox(defect);
        if (box.xMax <= box.xMin && box.yMax <= box.yMin) continue;

        const QString className = defectClassName(defect);
        dr::DefectOverlay overlay;
        overlay.cornerA = QPointF(box.xMin, box.yMin);
        overlay.cornerB = QPointF(box.xMax, box.yMax);
        overlay.label = className;
        overlay.color = QColor(colorForLabel(optIdField(defect, "class_id"), className));
        overlay.deleted = defectDeleted(defect);
        overlay.overLimit = optBoolField(defect, "is_over_limit").value_or(false);
        overlay.selected = (index == selected_);
        overlay.hidden = hideOverlays_ ||
                         (!classFilter_.isEmpty() && className != classFilter_);

        QString second;
        const QVariant confidence = defect.value(QStringLiteral("confidence"));
        if (confidence.isValid() && !confidence.isNull()) {
            second = QStringLiteral("%1%").arg(confidence.toDouble() * 100.0, 0, 'f', 0);
        }
        const std::optional<int> level = optIntField(defect, "severity_level");
        if (level.has_value()) {
            if (!second.isEmpty()) second += QLatin1Char(' ');
            second += QStringLiteral("%1级").arg(*level);
        }
        const QString size = sizeHintFor(box, spacing);
        if (!size.isEmpty()) {
            if (!second.isEmpty()) second += QLatin1Char(' ');
            second += size;
        }
        overlay.label2 = second;

        overlays.append(overlay);
    }
    return overlays;
}

void DefectPanel::setSourceSize(int width, int height) {
    sourceWidth_ = width;
    sourceHeight_ = height;
}

dr::DefectOverlay DefectPanel::viewToDataSpace(const dr::DefectOverlay& overlay, int turns,
                                                bool flipH, bool flipV) const {
    if (turns == 0 && !flipH && !flipV) return overlay;

    const int width = sourceWidth_ > 0 ? sourceWidth_ : 1;
    const int height = sourceHeight_ > 0 ? sourceHeight_ : 1;

    const auto back = [&](const QPointF& point) {
        QPointF result = point;
        if (turns != 0) {
            const QSizeF target = dr::Geometry::rotatedSize(width, height, turns);
            const int ti = qBound(0, int(point.x()), int(target.width()) - 1);
            const int tj = qBound(0, int(point.y()), int(target.height()) - 1);
            switch (((turns % 4) + 4) % 4) {
                case 1: result = QPointF(double(tj), double(height - 1 - ti)); break;
                case 2: result = QPointF(double(width - 1 - ti), double(height - 1 - tj)); break;
                case 3: result = QPointF(double(width - 1 - tj), double(ti)); break;
                default: break;
            }
        }
        if (flipH) result = dr::Geometry::mirrorHorizontal(result, width);
        if (flipV) result = dr::Geometry::mirrorVertical(result, height);
        return result;
    };

    dr::DefectOverlay out = overlay;
    out.cornerA = back(overlay.cornerA);
    out.cornerB = back(overlay.cornerB);
    return out;
}

void DefectPanel::setSelectedIndex(int index, bool scrollToRow) {
    const int clamped = (index >= 0 && index < defects_.size()) ? index : -1;
    if (clamped == selected_) {
        if (clamped >= 0 && scrollToRow) {
            const int row = rows_.indexOf(clamped);
            if (row >= 0) table_->scrollToItem(table_->item(row, 0));
        }
        return;
    }
    selected_ = clamped;

    const int row = clamped >= 0 ? rows_.indexOf(clamped) : -1;
    table_->blockSignals(true);
    table_->setCurrentCell(row >= 0 ? row : -1, 0);
    if (row >= 0 && scrollToRow) table_->scrollToItem(table_->item(row, 0));
    table_->blockSignals(false);

    emit selectionChanged(selected_);
}

std::optional<QVariantMap> DefectPanel::currentDefect() const {
    if (selected_ < 0 || selected_ >= defects_.size()) return std::nullopt;
    return defects_.at(selected_);
}

// -- 暂存 / 确认 --------------------------------------------------------------

void DefectPanel::applyStagedSnapshot(const QVector<QVariantMap>& snapshot) {
    defects_ = snapshot;
    if (selected_ >= defects_.size()) selected_ = -1;
}

void DefectPanel::onUndoStackChanged() {
    refreshTable();
    emit defectsChanged();
    emitPendingChanged();
}

void DefectPanel::emitPendingChanged() { emit pendingChangesChanged(hasPendingChanges()); }

void DefectPanel::onConfirmChanges() { confirmChanges(); }

void DefectPanel::confirmChanges() {
    if (repo_ == nullptr || imageId_ <= 0) return;
    if (!hasPendingChanges()) {
        emit statusMessage(QStringLiteral("没有未确认的修改"));
        return;
    }

    int written = 0;
    try {
        for (const QVariantMap& row : defects_) {
            const qint64 id = defectId(row);
            const QString className = defectClassName(row);
            const DefectBox box = defectBox(row);
            const std::optional<int> level = optIntField(row, "severity_level");
            const QString reason = row.value(QStringLiteral("reason")).toString();
            const bool deleted = defectDeleted(row);

            if (id <= 0) {
                // 新增（补录 / 复制）。
                repo_->addManualDefect(imageId_,
                                       className.isEmpty() ? QStringLiteral("未分类") : className,
                                       box, std::optional<double>(), level, std::optional<bool>(),
                                       reason, operatorName());
                ++written;
                continue;
            }

            const QVariantMap* base = findById(committed_, id);
            if (base == nullptr) continue;
            const bool baseDeleted = defectDeleted(*base);
            if (!baseDeleted && deleted) {
                repo_->deleteDefect(id, reason, operatorName());
                ++written;
                continue;
            }
            if (baseDeleted && !deleted) {
                repo_->restoreDefect(id, reason, operatorName());
                ++written;
                continue;
            }
            if (deleted) continue;  ///< 本来就删着、现在还删着

            std::optional<DefectBox> boxArg;
            if (!(box == defectBox(*base))) boxArg = box;
            const QString baseClass = defectClassName(*base);
            const QString classArg = (className != baseClass) ? className : QString();
            const std::optional<int> baseLevel = optIntField(*base, "severity_level");
            std::optional<int> levelArg;
            bool clearLevel = false;
            if (level != baseLevel) {
                if (level.has_value())
                    levelArg = level;
                else
                    clearLevel = true;
            }
            const QString baseReason = base->value(QStringLiteral("reason")).toString();
            const bool reasonChanged = reason != baseReason;
            if (!boxArg.has_value() && classArg.isEmpty() && !levelArg.has_value() &&
                !clearLevel && !reasonChanged) {
                continue;
            }
            repo_->modifyDefect(id, classArg, levelArg, std::optional<bool>(), boxArg, reason,
                                operatorName(), clearLevel);
            ++written;
        }
        repo_->refreshDefectCount(imageId_);
    } catch (const std::exception& error) {
        // 保留暂存，用户可重试（不做半套回滚：Repository 每个写各是一个事务）。
        QMessageBox::warning(this, QStringLiteral("确认失败"), QString::fromUtf8(error.what()));
        return;
    }

    // 重新拉库（顺带拿到新增行的真 id）作为新基线，撤销栈清空（不能再撤）。
    committed_ = repo_->listDefects(imageId_, true);
    defects_ = committed_;
    if (selected_ >= defects_.size()) selected_ = -1;
    undo_->clear();
    refreshTable();
    emit defectsChanged();
    updateGradeSuggestion();
    emitPendingChanged();
    emit statusMessage(QStringLiteral("已确认 %1 项修改并写入数据库").arg(written));
}

void DefectPanel::discardChanges() {
    if (!hasPendingChanges()) return;
    defects_ = committed_;
    if (selected_ >= defects_.size()) selected_ = -1;
    undo_->clear();
    refreshTable();
    emit defectsChanged();
    emitPendingChanged();
    emit statusMessage(QStringLiteral("已放弃未确认的修改"));
}

// -- 操作 --------------------------------------------------------------------

QString DefectPanel::gradeDisplayName(const QString& storedGrade) {
    if (storedGrade == kGradePass) return QStringLiteral("合格");
    if (storedGrade == kGradeRepair) return QStringLiteral("返修");
    if (storedGrade == kGradeScrap) return QStringLiteral("报废");
    if (storedGrade == kGradePending) return QStringLiteral("待定");
    return storedGrade;
}

int DefectPanel::activeDefectCount() const {
    int count = 0;
    for (const QVariantMap& defect : defects_) {
        if (!defectDeleted(defect)) ++count;
    }
    return count;
}

QString DefectPanel::grade() const {
    if (comboGrade_ == nullptr) return {};
    const QVariant data = comboGrade_->currentData();
    return data.isValid() ? data.toString() : comboGrade_->currentText();
}

void DefectPanel::setGrade(const QString& grade) {
    if (comboGrade_ == nullptr || grade.isEmpty()) return;
    const int index = comboGrade_->findData(grade);
    if (index >= 0) comboGrade_->setCurrentIndex(index);
}

QString DefectPanel::standard() const {
    return comboStandard_ != nullptr ? comboStandard_->currentText() : QString();
}

void DefectPanel::setStandard(const QString& standard) {
    if (comboStandard_ == nullptr || standard.isEmpty()) return;
    if (comboStandard_->currentText() == standard) return;
    const int index = comboStandard_->findText(standard);
    if (index >= 0) {
        comboStandard_->setCurrentIndex(index);
    } else {
        comboStandard_->addItem(standard);
        comboStandard_->setCurrentText(standard);
    }
}

void DefectPanel::setOverlaysHidden(bool hidden) {
    if (hideOverlays_ == hidden) return;
    hideOverlays_ = hidden;
    if (checkHideOverlays_ != nullptr) {
        const QSignalBlocker blocker(checkHideOverlays_);
        checkHideOverlays_->setChecked(hidden);
    }
    emit defectsChanged();
}

void DefectPanel::setClassFilter(const QString& className) {
    classFilter_ = className;
    if (comboFilter_ != nullptr) {
        const QSignalBlocker blocker(comboFilter_);
        const int index = comboFilter_->findData(className);
        comboFilter_->setCurrentIndex(index >= 0 ? index : 0);
    }
    refreshTable();
    emit defectsChanged();
}

void DefectPanel::setViewTransform(int quarterTurns, bool flipHorizontal, bool flipVertical) {
    if (quarterTurns_ == quarterTurns && flipHorizontal_ == flipHorizontal &&
        flipVertical_ == flipVertical) {
        return;
    }
    quarterTurns_ = quarterTurns;
    flipHorizontal_ = flipHorizontal;
    flipVertical_ = flipVertical;
    emit defectsChanged();  ///< 变换后叠加大小要重算
}

void DefectPanel::openEditor(int index) {
    if (repo_ == nullptr || index < 0 || index >= defects_.size()) return;
    const std::optional<QVariantMap> defect = defects_.at(index);
    if (!defect.has_value()) return;

    QStringList classNames;
    try {
        for (const QVariantMap& row : repo_->listDefectClasses()) {
            const QString name = row.value(QStringLiteral("name")).toString();
            if (!name.isEmpty()) classNames << name;
        }
    } catch (const std::exception& error) {
        Logger::instance().app(QStringLiteral("WARNING"), QString::fromLatin1(kLogger),
                               QStringLiteral("读取缺陷类别失败：%1")
                                   .arg(QString::fromUtf8(error.what())));
        emit statusMessage(QStringLiteral("缺陷类别读取失败，无法修改类别"));
    }

    DefectEditDialog::Initial initial;
    initial.className = defectClassName(*defect);
    initial.severity = optIntField(*defect, "severity_level");
    initial.reason = defect->value(QStringLiteral("reason")).toString();
    const bool deleted = defectDeleted(*defect);

    DefectEditDialog dialog(classNames, initial, deleted, this);
    if (dialog.exec() != QDialog::Accepted) return;

    switch (dialog.action()) {
        case DefectEditDialog::Action::kSave: {
            const QString className = dialog.className();
            const std::optional<int> level = dialog.severity();
            const QString reason = dialog.reason();
            if (className == defectClassName(*defect) &&
                level == optIntField(*defect, "severity_level") &&
                reason == defect->value(QStringLiteral("reason")).toString()) {
                emit statusMessage(QStringLiteral("内容没有变化，未保存"));
                return;
            }
            QVector<QVariantMap> after = defects_;
            QVariantMap& row = after[index];
            row.insert(QStringLiteral("class_name"), className);
            QVariant classId;
            const QMap<QString, qint64> classMap = repo_->classNameMap();
            if (classMap.contains(className)) classId = classMap.value(className);
            row.insert(QStringLiteral("class_id"), classId);
            if (level.has_value())
                row.insert(QStringLiteral("severity_level"), *level);
            else
                row.insert(QStringLiteral("severity_level"), QVariant());
            row.insert(QStringLiteral("reason"), reason);
            undo_->push(new SnapshotCommand(this, defects_, after, QStringLiteral("改字段")));
            emit statusMessage(QStringLiteral("已暂存修改（待确认）"));
            break;
        }
        case DefectEditDialog::Action::kDelete:
            deleteDefectAt(index, dialog.reason());
            break;
        case DefectEditDialog::Action::kRestore:
            restoreDefectAt(index, dialog.reason());
            break;
        default:
            break;
    }
}

QString DefectPanel::operatorName() const {
    if (db_ == nullptr) return {};
    return db_->getSetting(QString::fromLatin1(kKeyOperator), QString()).toString();
}

void DefectPanel::onRowClicked(int row, int column) {
    Q_UNUSED(column)
    if (row < 0 || row >= rows_.size()) return;
    selected_ = -1;
    setSelectedIndex(rows_.at(row), false);
    emit listRowClicked(rows_.at(row));
}

void DefectPanel::onRowDoubleClicked(int row, int column) {
    Q_UNUSED(column)
    if (row < 0 || row >= rows_.size()) return;
    const int index = rows_.at(row);
    selected_ = -1;
    setSelectedIndex(index, false);
    emit listRowClicked(index);
    openEditor(index);
}

void DefectPanel::onConfirmReview() {
    if (imageId_ <= 0 || record_.isEmpty()) {
        emit statusMessage(QStringLiteral("请先选择一张影像"));
        return;
    }
    const QString grade = this->grade();

    QVariantMap fields;
    fields.insert(QStringLiteral("quality_grade"), grade);
    fields.insert(QStringLiteral("detect_status"), QString::fromLatin1(STATUS_REVIEWED));
    fields.insert(QStringLiteral("reviewed_at"),
                  QDateTime::currentDateTime().toString(Qt::ISODate));
    fields.insert(QStringLiteral("inspector"), operatorName());

    try {
        repo_->updateImage(imageId_, fields);
    } catch (const std::exception& error) {
        QMessageBox::warning(this, QStringLiteral("评定失败"), QString::fromUtf8(error.what()));
        return;
    }
    record_ = repo_->getImage(imageId_);
    refreshTable();
    emit gradeConfirmed();
    emit statusMessage(QStringLiteral("已确认评定：%1").arg(grade));
}

void DefectPanel::updateGradeSuggestion() {
    if (imageId_ <= 0 || repo_ == nullptr) {
        labelGradeSuggest_->clear();
        return;
    }
    try {
        const JudgementResult judged = repo_->judgeImage(imageId_);
        labelGradeSuggest_->setText(QStringLiteral("<b>%1</b>").arg(judged.grade));
    } catch (const std::exception& error) {
        labelGradeSuggest_->setText(QStringLiteral("<span style='color:#e6a23c'>无法判定：%1"
                                                   "</span>")
                                        .arg(QString::fromUtf8(error.what())));
    }
}

void DefectPanel::loadGrade(const QVariantMap& record) {
    const QString grade = record.value(QStringLiteral("quality_grade")).toString();
    if (grade.isEmpty()) return;
    const int index = comboGrade_->findData(grade);
    if (index >= 0) comboGrade_->setCurrentIndex(index);
}

void DefectPanel::onShowDeletedToggled(bool checked) {
    if (db_ != nullptr) db_->setSetting(QString::fromLatin1(kKeyReviewShowDeleted), checked);
    refreshTable();
    emit defectsChanged();
}

void DefectPanel::onFilterChanged() {
    classFilter_ = comboFilter_ != nullptr ? comboFilter_->currentData().toString() : QString();
    refreshTable();
    emit defectsChanged();
}

void DefectPanel::onHideOverlaysToggled(bool checked) {
    hideOverlays_ = checked;
    emit defectsChanged();
}

void DefectPanel::onCalibrate() {
    if (imageId_ <= 0) {
        emit statusMessage(QStringLiteral("请先选择一张影像"));
        return;
    }
    emit calibrateRequested();
}

void DefectPanel::onImport() { emit importRequested(); }
void DefectPanel::onExport() { emit exportRequested(); }

// -- 画布交互的暂存入口 -------------------------------------------------------
// 这些函数只改**内存工作副本**，不碰数据库。压进撤销栈，Ctrl+Z/Y 在这里生效；
// 真正的落库在 confirmChanges()。

bool DefectPanel::moveDefect(int index, const dr::DefectOverlay& viewRect,
                             const QString& reason) {
    if (index < 0 || index >= defects_.size()) return false;
    const std::optional<QVariantMap> defect = defects_.at(index);
    if (!defect.has_value() || defectDeleted(*defect)) return false;

    const dr::DefectOverlay inDataSpace =
        viewToDataSpace(viewRect, quarterTurns_, flipHorizontal_, flipVertical_);

    DefectBox box;
    box.xMin = std::min(inDataSpace.cornerA.x(), inDataSpace.cornerB.x());
    box.yMin = std::min(inDataSpace.cornerA.y(), inDataSpace.cornerB.y());
    box.xMax = std::max(inDataSpace.cornerA.x(), inDataSpace.cornerB.x());
    box.yMax = std::max(inDataSpace.cornerA.y(), inDataSpace.cornerB.y());

    if (box == defectBox(*defect)) return false;
    if (box.xMax - box.xMin <= 0.0 || box.yMax - box.yMin <= 0.0) {
        emit statusMessage(QStringLiteral("框已退化为零面积，未保存"));
        return false;
    }

    QVector<QVariantMap> after = defects_;
    setBoxFields(after[index], box);
    // 复核改了位置 → 来源标为「复核」（确认时 Repository 也会写同样的值）。
    after[index].insert(QStringLiteral("source"), QString::fromLatin1(SOURCE_REVIEW));
    undo_->push(new SnapshotCommand(this, defects_, after,
                                    reason.isEmpty() ? QStringLiteral("移动框") : reason));
    emit statusMessage(QStringLiteral("已暂存框位置（待确认）"));
    return true;
}

bool DefectPanel::deleteDefectAt(int index, const QString& reason) {
    Q_UNUSED(reason)
    if (index < 0 || index >= defects_.size()) return false;
    const std::optional<QVariantMap> defect = defects_.at(index);
    if (!defect.has_value() || defectDeleted(*defect)) return false;

    QVector<QVariantMap> after = defects_;
    after[index].insert(QStringLiteral("status"), QString::fromLatin1(DEFECT_DELETED));
    undo_->push(new SnapshotCommand(this, defects_, after, QStringLiteral("删除")));
    emit statusMessage(QStringLiteral("已暂存删除（待确认）"));
    return true;
}

bool DefectPanel::restoreDefectAt(int index, const QString& reason) {
    Q_UNUSED(reason)
    if (index < 0 || index >= defects_.size()) return false;
    const std::optional<QVariantMap> defect = defects_.at(index);
    if (!defect.has_value() || !defectDeleted(*defect)) return false;

    QVector<QVariantMap> after = defects_;
    after[index].insert(QStringLiteral("status"), QString::fromLatin1(DEFECT_ACTIVE));
    undo_->push(new SnapshotCommand(this, defects_, after, QStringLiteral("恢复")));
    emit statusMessage(QStringLiteral("已暂存恢复（待确认）"));
    return true;
}

qint64 DefectPanel::addDefect(const QString& className, const dr::DefectOverlay& viewBox,
                              const QString& comment) {
    if (imageId_ <= 0) return 0;

    const dr::DefectOverlay inDataSpace =
        viewToDataSpace(viewBox, quarterTurns_, flipHorizontal_, flipVertical_);

    DefectBox box;
    box.xMin = std::min(inDataSpace.cornerA.x(), inDataSpace.cornerB.x());
    box.yMin = std::min(inDataSpace.cornerA.y(), inDataSpace.cornerB.y());
    box.xMax = std::max(inDataSpace.cornerA.x(), inDataSpace.cornerB.x());
    box.yMax = std::max(inDataSpace.cornerA.y(), inDataSpace.cornerB.y());
    if (box.xMax <= box.xMin || box.yMax <= box.yMin) return 0;

    const QString name = className.isEmpty() ? QStringLiteral("未分类") : className;
    QVariantMap row;
    row.insert(QStringLiteral("result_id"), nextTempId_--);
    row.insert(QStringLiteral("source"), QString::fromLatin1(SOURCE_MANUAL));
    row.insert(QStringLiteral("status"), QString::fromLatin1(DEFECT_ACTIVE));
    row.insert(QStringLiteral("class_name"), name);
    if (repo_ != nullptr) {
        const QMap<QString, qint64> classMap = repo_->classNameMap();
        if (classMap.contains(name)) row.insert(QStringLiteral("class_id"), classMap.value(name));
    }
    setBoxFields(row, box);
    row.insert(QStringLiteral("reason"),
               comment.isEmpty() ? QStringLiteral("复核补录漏检") : comment);

    QVector<QVariantMap> after = defects_;
    after.append(row);
    const qint64 tempId = nextTempId_ + 1;  ///< 刚占用的那个负数
    undo_->push(new SnapshotCommand(this, defects_, after, QStringLiteral("新增")));
    emit statusMessage(QStringLiteral("已暂存补录（待确认）"));
    return tempId;
}

void DefectPanel::duplicateDefect(int index) {
    if (index < 0 || index >= defects_.size()) return;
    const QVariantMap& source = defects_.at(index);

    const DefectBox box0 = defectBox(source);
    const double dx = std::max(8.0, (box0.xMax - box0.xMin) * 0.05);
    const double dy = std::max(8.0, (box0.yMax - box0.yMin) * 0.05);

    QVariantMap row = source;
    row.insert(QStringLiteral("result_id"), nextTempId_--);
    row.insert(QStringLiteral("source"), QString::fromLatin1(SOURCE_MANUAL));
    row.insert(QStringLiteral("status"), QString::fromLatin1(DEFECT_ACTIVE));
    row.insert(QStringLiteral("confidence"), QVariant());
    DefectBox box;
    box.xMin = box0.xMin + dx;
    box.yMin = box0.yMin + dy;
    box.xMax = box0.xMax + dx;
    box.yMax = box0.yMax + dy;
    setBoxFields(row, box);

    QVector<QVariantMap> after = defects_;
    after.append(row);
    undo_->push(new SnapshotCommand(this, defects_, after, QStringLiteral("复制")));
    emit statusMessage(QStringLiteral("已暂存复制（待确认）"));
}

}  // namespace weld
