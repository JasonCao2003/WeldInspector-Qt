#include "ui/review/DefectPanel.h"

#include <QBrush>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QFont>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextEdit>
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
#include "ui/review/DefectFields.h"
#include "ui/table_utils.h"

namespace weld {
namespace {

constexpr const char* kLogger = "weldinspector.ui.defectpanel";

/// 已删除行的统一灰。比默认前景暗一档，读起来像「退到了背景里」。
const QString kDeletedColor = QStringLiteral("#94A3B8");

/// 表格列宽比例（缺陷表只有 5 列且名字长，用比例比固定像素稳）。
const QVector<double> kColumnWeights = {2.2, 1.15, 0.7, 0.7, 0.85};

/// 叠加大小的显示文本（mm / mm²）。未标定时返回空串。
///
/// ⚠️ 未标定时**必须**返回空串而不是「按 1.0 mm/px 算一个数」：
///    一个看起来专业、实际错 5 倍的长度比没有长度危险得多。
QString sizeHintFor(const DefectBox& box, const dr::PixelSpacing* spacing) {
    if (spacing == nullptr || !spacing->isPhysicalValid()) return {};

    const QPointF topLeft(box.xMin, box.yMin);
    const QPointF bottomRight(box.xMax, box.yMax);
    const QSizeF size(qAbs(box.xMax - box.xMin), qAbs(box.yMax - box.yMin));

    bool lengthValid = false;
    const double widthMm = dr::Geometry::lengthMm(topLeft, bottomRight, *spacing, &lengthValid);
    const double areaMm2 = dr::Geometry::areaMm2(size, *spacing);
    if (!lengthValid || widthMm <= 0.0) return {};

    return QStringLiteral("%1mm / %2mm²")
        .arg(widthMm, 0, 'f', 2)
        .arg(areaMm2, 0, 'f', 2);
}

}  // namespace

// -- 构建 --------------------------------------------------------------------

DefectPanel::DefectPanel(QWidget* parent) : QWidget(parent) { buildUi(); }

void DefectPanel::buildUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(6);

    // ⚠️ 措辞不能指向「右侧」/「列表」—— 人工复核已经没有选片列表了。
    //    提示要告诉用户**下一步去哪**，而不是描述一个不存在的控件。
    //    （这类「提示语指向已删除的控件」的文案，改布局时最容易漏。）
    labelStatus_ = new QLabel(tr("请从「智能评片」或「历史任务」打开一张影像"), this);
    labelStatus_->setWordWrap(true);
    root->addWidget(labelStatus_);

    checkShowDeleted_ = new QCheckBox(tr("显示已删除的缺陷"), this);
    checkShowDeleted_->setToolTip(
        QStringLiteral("软删的缺陷仍在库里。复查误检时要对照删掉了什么，"
                       "所以这是个长期偏好，跨会话保持。"));
    connect(checkShowDeleted_, &QCheckBox::toggled, this,
            &DefectPanel::onShowDeletedToggled);
    root->addWidget(checkShowDeleted_);

    // -- 缺陷表 ------------------------------------------------------------
    auto* groupDefects = new QGroupBox(tr("缺陷"), this);
    auto* defectsLayout = new QVBoxLayout(groupDefects);
    table_ = new QTableWidget(0, 5, groupDefects);
    // ⚠️ 跨行的列表里，只有第一行带 setHorizontalHeaderLabels —— 后面
    //    几行是裸字符串，机械替换扫不到，会漏成「Class / Confidence / 等级」。
    table_->setHorizontalHeaderLabels({tr("类别"), tr("置信度"), tr("等级"),
                                       tr("超标"), tr("来源")});
    table_->verticalHeader()->setVisible(false);
    table_->setSelectionBehavior(QAbstractItemView::SelectionBehavior::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SelectionMode::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::EditTrigger::NoEditTriggers);
    table_->setHorizontalScrollBarPolicy(Qt::ScrollBarPolicy::ScrollBarAlwaysOff);
    table_->setWordWrap(false);
    connect(table_, &QTableWidget::cellClicked, this, &DefectPanel::onRowClicked);
    defectsLayout->addWidget(table_);
    root->addWidget(groupDefects, 1);

    // -- 复核操作 ----------------------------------------------------------
    auto* groupOps = new QGroupBox(tr("复核操作"), this);
    auto* form = new QFormLayout(groupOps);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    comboClass_ = new QComboBox(groupOps);
    form->addRow(tr("缺陷类别"), comboClass_);

    comboSeverity_ = new QComboBox(groupOps);
    comboSeverity_->addItem(tr("未定级"), noSeverityData());
    for (int level : kReviewSeverities)
        comboSeverity_->addItem(tr("%1级").arg(level), QVariant(level));
    form->addRow(tr("缺陷等级"), comboSeverity_);

    textReason_ = new QTextEdit(groupOps);
    textReason_->setPlaceholderText(tr("复核依据，会记入变更历史"));
    textReason_->setMaximumHeight(64);
    form->addRow(tr("备注"), textReason_);

    auto* opsRow = new QHBoxLayout;
    auto* buttonSave = new QPushButton(tr("保存修改"), groupOps);
    connect(buttonSave, &QPushButton::clicked, this, &DefectPanel::onApplyModify);
    auto* buttonDelete = new QPushButton(tr("删除误检"), groupOps);
    connect(buttonDelete, &QPushButton::clicked, this, &DefectPanel::onApplyDelete);
    auto* buttonRestore = new QPushButton(tr("恢复"), groupOps);
    connect(buttonRestore, &QPushButton::clicked, this, &DefectPanel::onApplyRestore);
    opsRow->addWidget(buttonSave);
    opsRow->addWidget(buttonDelete);
    opsRow->addWidget(buttonRestore);
    form->addRow(opsRow);

    auto* buttonAdd = new QPushButton(tr("新增漏检（Alt+拖拽框选）"), groupOps);
    connect(buttonAdd, &QPushButton::clicked, this, &DefectPanel::onAddDefectClicked);
    form->addRow(buttonAdd);

    auto* buttonEditBox = new QPushButton(tr("编辑选中框坐标"), groupOps);
    connect(buttonEditBox, &QPushButton::clicked, this, &DefectPanel::onEditBox);
    form->addRow(buttonEditBox);

    auto* calibrateRow = new QHBoxLayout;
    // ⚠️ 三个按钮并排放在 ~310px 的侧栏里，「像素间距标定」六个字会被
    //    截成「素间距标」—— 看起来像乱码，比省略号更容易误导。
    //    标签压到 4 字，全称进 ToolTip。
    auto* buttonCalibrate = new QPushButton(tr("间距标定"), groupOps);
    buttonCalibrate->setToolTip(QStringLiteral("像素间距标定：输入像质计距离，"
                                              "换算 mm/px 并回算全部缺陷的实际尺寸"));
    connect(buttonCalibrate, &QPushButton::clicked, this, &DefectPanel::onCalibrate);
    auto* buttonImport = new QPushButton(tr("导入"), groupOps);
    buttonImport->setToolTip(tr("导入 labelme JSON 里的缺陷"));
    connect(buttonImport, &QPushButton::clicked, this, &DefectPanel::onImport);
    auto* buttonExport = new QPushButton(tr("导出"), groupOps);
    // ⚠️ 与「另存为」同一条路径：**图片 + JSON**，不是只导标注。
    buttonExport->setToolTip(
        tr("导出当前影像（PNG / JPEG / BMP / TIFF）并附一份同名标注 JSON"));
    connect(buttonExport, &QPushButton::clicked, this, &DefectPanel::onExport);
    calibrateRow->addWidget(buttonCalibrate);
    calibrateRow->addWidget(buttonImport);
    calibrateRow->addWidget(buttonExport);
    form->addRow(calibrateRow);

    auto* buttonChangelog = new QPushButton(tr("变更历史"), groupOps);
    connect(buttonChangelog, &QPushButton::clicked, this, &DefectPanel::onChangelog);
    form->addRow(buttonChangelog);

    root->addWidget(groupOps);

    // -- 质量等级 ----------------------------------------------------------
    auto* groupGrade = new QGroupBox(tr("质量等级"), this);
    auto* gradeForm = new QFormLayout(groupGrade);
    gradeForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    comboGrade_ = new QComboBox(groupGrade);
    // ⚠️ 等级是**写进数据库的值**（quality_grade 列里存的就是「合格」这种
    //    中文）。绝不能让显示语言决定存什么 —— 英文界面下选中 "Pass"
    //    会往库里写 "Pass"，历史数据立刻分成两套，统计与判据全乱。
    //    做法：下拉项的 text 是译文，userData 永远是那个稳定的中文值，
    //    读的时候取 currentData()。
    for (const QString& grade : allGrades()) {
        comboGrade_->addItem(gradeDisplayName(grade), grade);
    }
    gradeForm->addRow(tr("评定结论"), comboGrade_);

    labelGradeSuggest_ = new QLabel(groupGrade);
    labelGradeSuggest_->setWordWrap(true);
    gradeForm->addRow(tr("规则建议"), labelGradeSuggest_);

    auto* buttonConfirm = new QPushButton(tr("确认评定"), groupGrade);
    buttonConfirm->setObjectName(QStringLiteral("primaryButton"));
    connect(buttonConfirm, &QPushButton::clicked, this, &DefectPanel::onConfirmReview);
    gradeForm->addRow(buttonConfirm);

    root->addWidget(groupGrade);
}

void DefectPanel::setDataLayer(Database* db, Repository* repo) {
    db_ = db;
    repo_ = repo;

    // 没数据源就整体只读 —— 而不是让用户点了才弹「未初始化」。
    const bool ready = db_ != nullptr && repo_ != nullptr;
    for (QWidget* widget : findChildren<QWidget*>()) {
        if (widget == this) continue;
        if (qobject_cast<QTableWidget*>(widget) != nullptr) continue;  ///< 表格只读即可
        widget->setEnabled(ready);
    }
    table_->setEnabled(ready);

    if (ready) {
        checkShowDeleted_->setChecked(
            db_->getSetting(QString::fromLatin1(kKeyReviewShowDeleted), false).toBool());
        reloadClasses();
    }
}

// -- 数据 --------------------------------------------------------------------

void DefectPanel::setImage(const QVariantMap& record, const QVector<QVariantMap>& defects) {
    record_ = record;
    defects_ = defects;
    selected_ = -1;

    // ⚠️ imageId_ 必须从 record 里取。早先这里只存 record_ 不存 id，
    //    于是 imageId_ 永远是 0 —— 而 6 个函数都以 `imageId_ <= 0` 为
    //    「没有影像」直接 return：reloadDefects / 判定建议 / 确认评定 /
    //    补录漏检 / 新增缺陷全部静默失效，界面上只是一切看着正常，
    //    刷新一下数据就没了。这种「静默不干活」的 bug 最难查。
    imageId_ = record.value(QStringLiteral("image_id")).toLongLong();

    reloadClasses();
    refreshTable();
    loadGrade(record);
    updateGradeSuggestion();
    emit selectionChanged(-1);
}

void DefectPanel::clear() {
    imageId_ = 0;
    record_.clear();
    defects_.clear();
    selected_ = -1;
    quarterTurns_ = 0;
    flipHorizontal_ = false;
    flipVertical_ = false;
    sourceWidth_ = 0;
    sourceHeight_ = 0;
    table_->setRowCount(0);
    labelStatus_->setText(tr("请从「智能评片」或「历史任务」打开一张影像"));
    labelGradeSuggest_->clear();
    emit selectionChanged(-1);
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

void DefectPanel::reloadDefects() {
    if (repo_ == nullptr || imageId_ <= 0) return;
    defects_ = repo_->listDefects(imageId_, checkShowDeleted_->isChecked());
    // 刷新后原选中项可能已越界（被删的那一条），钳回去。
    if (selected_ >= defects_.size()) selected_ = defects_.size() - 1;
    refreshTable();
}

void DefectPanel::reloadClasses() {
    if (repo_ == nullptr) return;
    comboClass_->clear();
    try {
        // ⚠️ 返回的是 QVector<QVariantMap>（不是 pair 列表）——
        //    按 pair 解引用会编出「QMap 没有 second」这种看不懂的错。
        for (const QVariantMap& row : repo_->listDefectClasses()) {
            const QString name = row.value(QStringLiteral("name")).toString();
            const QVariant classId = row.value(QStringLiteral("class_id"));
            if (name.isEmpty()) continue;
            comboClass_->addItem(name, classId);
        }
    } catch (const std::exception& error) {
        Logger::instance().app(QStringLiteral("WARNING"), QString::fromLatin1(kLogger),
                               QStringLiteral("读取缺陷类别失败：%1")
                                   .arg(QString::fromUtf8(error.what())));
        emit statusMessage(tr("缺陷类别读取失败，无法修改类别"));
    }
}

void DefectPanel::refreshTable() {
    table_->setRowCount(defects_.size());
    if (!defects_.isEmpty()) fitColumns(table_, kColumnWeights, 56);

    int active = 0;
    for (int row = 0; row < defects_.size(); ++row) {
        const QVariantMap& defect = defects_.at(row);
        const QString className = defectClassName(defect);
        const bool deleted = defectDeleted(defect);
        if (!deleted) ++active;

        const auto setCell = [this, deleted](int r, int column, const QString& text,
                                             const QString& color) {
            auto* item = new QTableWidgetItem(text);
            if (deleted) {
                // 已删除的行**删除线 + 灰字**：留着是为了对照「当初删了什么」，
                // 不做视觉区分会和有效缺陷混在一起。
                QFont font = item->font();
                font.setStrikeOut(true);
                item->setFont(font);
                item->setForeground(QBrush(QColor(kDeletedColor)));
            } else if (!color.isEmpty()) {
                item->setForeground(QBrush(QColor(color)));
            }
            // 侧栏窄，类别名常被省略成 "circular..."，tooltip 给全文。
            item->setToolTip(text);
            table_->setItem(r, column, item);
        };

        setCell(row, 0, className,
                colorForLabel(optIdField(defect, "class_id"), className));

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
        setCell(row, 4, source == QLatin1String(SOURCE_MANUAL) ? QStringLiteral("人工")
                                                              : QStringLiteral("AI"),
                source == QLatin1String(SOURCE_MANUAL) ? QStringLiteral("#3B82F6") : QString());
    }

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
        if (box.xMax <= box.xMin && box.yMax <= box.yMin) continue;  ///< 无效框

        const QString className = defectClassName(defect);
        dr::DefectOverlay overlay;
        overlay.cornerA = QPointF(box.xMin, box.yMin);
        overlay.cornerB = QPointF(box.xMax, box.yMax);
        overlay.label = className;
        overlay.color = QColor(colorForLabel(optIdField(defect, "class_id"), className));
        overlay.deleted = defectDeleted(defect);
        overlay.overLimit = optBoolField(defect, "is_over_limit").value_or(false);
        overlay.selected = (index == selected_);

        // 第二行：置信度 · 尺寸 · 等级。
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
    // 视图 → 数据层。必须与 ImageCanvas / DefectOverlay::transformed() 的
    // 正向映射严格互逆，否则每次变换都会累积一点误差。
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
    if (clamped == selected_) return;
    selected_ = clamped;

    // ⚠️ 必须 blockSignals：否则 setCurrentRow 会再触发 onRowClicked，
    //    造成「选中」信号发两次、画布收到两个下标。
    table_->blockSignals(true);
    table_->setCurrentCell(clamped >= 0 ? clamped : -1, 0);
    if (clamped >= 0 && scrollToRow) table_->scrollToItem(table_->item(clamped, 0));
    table_->blockSignals(false);

    // 把选中行的值回填到编辑控件，用户直接点「保存修改」即可。
    const std::optional<QVariantMap> defect = currentDefect();
    if (defect.has_value()) {
        const int classIndex = comboClass_->findData(defect->value(QStringLiteral("class_id")));
        if (classIndex >= 0) comboClass_->setCurrentIndex(classIndex);
        const std::optional<int> level = optIntField(*defect, "severity_level");
        comboSeverity_->setCurrentIndex(level.has_value()
                                           ? comboSeverity_->findData(QVariant(*level))
                                           : 0);
        textReason_->setPlainText(defect->value(QStringLiteral("reason")).toString());
    } else {
        comboSeverity_->setCurrentIndex(0);
        textReason_->clear();
    }

    emit selectionChanged(selected_);
}

std::optional<QVariantMap> DefectPanel::currentDefect() const {
    if (selected_ < 0 || selected_ >= defects_.size()) return std::nullopt;
    return defects_.at(selected_);
}

// -- 操作 --------------------------------------------------------------------

QString DefectPanel::gradeDisplayName(const QString& storedGrade) {
    // ⚠️ 这是**显示层**的唯一翻译点。存储值永远是 core/rules.h 里的
    //    中文常量，界面按当前语言显示。两边分开之后，切语言不会动到数据。
    if (storedGrade == kGradePass) return tr("合格");
    if (storedGrade == kGradeRepair) return tr("返修");
    if (storedGrade == kGradeScrap) return tr("报废");
    if (storedGrade == kGradePending) return tr("待定");
    return storedGrade;  ///< 认不出的原样显示，别吞掉
}

int DefectPanel::activeDefectCount() const {
    int count = 0;
    for (const QVariantMap& defect : defects_) {
        if (!defectDeleted(defect)) ++count;
    }
    return count;
}

QString DefectPanel::grade() const {
    // ⚠️ 取 userData 而不是 currentText()：text 是译文，data 才是要落库/
    //    写进评定 JSON 的稳定值。用 text 的话，同一个影像在中文界面评
    //    一次、英文界面评一次，数据库里会出现两种「合格」。
    if (comboGrade_ == nullptr) return {};
    const QVariant data = comboGrade_->currentData();
    return data.isValid() ? data.toString() : comboGrade_->currentText();
}

void DefectPanel::setGrade(const QString& grade) {
    if (comboGrade_ == nullptr || grade.isEmpty()) return;
    const int index = comboGrade_->findData(grade);
    if (index >= 0) comboGrade_->setCurrentIndex(index);
}

bool DefectPanel::commitPendingEdits() {
    if (repo_ == nullptr || selected_ < 0 || selected_ >= defects_.size()) return false;

    const std::optional<QVariantMap> defect = defects_.at(selected_);
    if (!defect.has_value() || defectDeleted(*defect)) return false;

    const QString className = comboClass_->currentText().trimmed();
    const QVariant levelData = comboSeverity_->currentData();
    // ⚠️「未定级」是无数据条目 —— 必须转 nullopt，不能拿 0 顶替，
    //    否则「原本未定级」会被记成「已定为 0 级」。
    const std::optional<int> level =
        levelData.isValid() && levelData.toInt() > 0
            ? std::optional<int>(levelData.toInt())
            : std::nullopt;
    const QString reason = textReason_->toPlainText().trimmed();

    // 与库里的现值比一比：没变就别写库 —— 否则每次翻页都产生一条
    // 「什么都没改」的审计记录，几百张片子后变更历史就没法看了。
    const QString storedClass = defectClassName(*defect);
    const std::optional<int> storedLevel = optIntField(*defect, "severity_level");
    const QString storedReason = defect->value(QStringLiteral("reason")).toString();
    if (className == storedClass && level == storedLevel && reason == storedReason) {
        return false;
    }

    try {
        repo_->modifyDefect(defectId(*defect), className, level, std::optional<bool>(),
                            std::optional<DefectBox>(), reason, operatorName());
    } catch (const std::exception& error) {
        emit statusMessage(tr("保存失败：%1").arg(QString::fromUtf8(error.what())));
        return false;
    }

    reloadDefects();
    emit defectsChanged();
    emit statusMessage(tr("已保存修改"));
    return true;
}

bool DefectPanel::requireSelection() {
    if (selected_ >= 0 && selected_ < defects_.size()) return true;
    QMessageBox::information(this, tr("提示"),
                             QStringLiteral("请先选中一条缺陷。"));
    return false;
}

void DefectPanel::afterChange() {
    reloadDefects();
    emit defectsChanged();
    updateGradeSuggestion();
    emit statusMessage(tr("已更新，复核记录已写入变更历史"));
}

/// 当前操作人。写进每一条变更记录，是审计链的一环。
///
/// 拿不到就退成空串：Repository 照常写入，只是这条记录看不出是谁改的。
/// 比抛异常挡住复核强 —— 用户不会因为「没设操作人」就完全不干活。
QString DefectPanel::operatorName() const {
    if (db_ == nullptr) return {};
    return db_->getSetting(QString::fromLatin1(kKeyOperator), QString()).toString();
}

void DefectPanel::onRowClicked(int row, int column) {
    Q_UNUSED(column)
    if (row < 0 || row >= defects_.size()) return;
    selected_ = -1;  ///< 强制走 setSelectedIndex 的赋值路径
    setSelectedIndex(row, false);
}

void DefectPanel::onApplyModify() {
    if (!requireSelection()) return;
    const std::optional<QVariantMap> defect = currentDefect();
    if (!defect.has_value()) return;

    const QString className = comboClass_->currentText().trimmed();
    // 「未定级」是**无数据**条目 —— 必须转成 nullopt，绝不能用 0 顶替，
    // 否则「原本未定级」会被记成「已定为 0 级」，审计记录失真。
    const QVariant levelData = comboSeverity_->currentData();
    const std::optional<int> level =
        levelData.isValid() && levelData.toInt() > 0 ? std::optional<int>(levelData.toInt())
                                                    : std::nullopt;
    const QString reason = textReason_->toPlainText().trimmed();

    // 与库里现值比对：没变就不写、不记。改一次就刷一次表的界面上，
    // 「保存」按钮按十次会产生十条一模一样的审计记录。
    const QString storedClass = defectClassName(*defect);
    const std::optional<int> storedLevel = optIntField(*defect, "severity_level");
    const QString storedReason = defect->value(QStringLiteral("reason")).toString();
    if (className == storedClass && level == storedLevel && reason == storedReason) {
        emit statusMessage(tr("内容没有变化，未保存"));
        return;
    }

    try {
        // ⚠️ level 为空时必须**显式写 NULL**，「未定级」是个真实取值。
        //    modifyDefect 的 severityLevel 参数把 nullopt 占作「不改这个
        //    字段」了，所以清空要走 clearSeverityLevel —— 否则用户把等级
        //    从「2 级」改回「未定级」，界面上看着改了，库里纹丝不动。
        repo_->modifyDefect(defectId(*defect), className, level, std::optional<bool>(),
                            std::optional<DefectBox>(), reason, operatorName(),
                            !level.has_value());
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("保存失败"),
                             QString::fromUtf8(error.what()));
        return;
    }
    afterChange();
}

void DefectPanel::onApplyDelete() {
    if (!requireSelection()) return;
    const std::optional<QVariantMap> defect = currentDefect();
    if (!defect.has_value()) return;

    if (QMessageBox::question(
            this, QStringLiteral("确认删除"),
            QStringLiteral("将删除缺陷「%1」。该操作会记入变更历史，可用「恢复」撤销。")
                .arg(defectClassName(*defect))) != QMessageBox::Yes) {
        return;
    }

    const QString reason = textReason_->toPlainText().trimmed();
    try {
        repo_->deleteDefect(defectId(*defect), reason, operatorName());
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("删除失败"),
                             QString::fromUtf8(error.what()));
        return;
    }
    afterChange();
}

void DefectPanel::onApplyRestore() {
    if (!requireSelection()) return;
    const std::optional<QVariantMap> defect = currentDefect();
    if (!defect.has_value() || !defectDeleted(*defect)) {
        emit statusMessage(tr("选中的缺陷未被删除，无需恢复"));
        return;
    }
    const QString reason = textReason_->toPlainText().trimmed();
    try {
        repo_->restoreDefect(defectId(*defect), reason, operatorName());
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("恢复失败"),
                             QString::fromUtf8(error.what()));
        return;
    }
    afterChange();
}

void DefectPanel::onAddDefectClicked() {
    if (imageId_ <= 0) {
        emit statusMessage(tr("请先选择一张影像"));
        return;
    }
    emit statusMessage(tr("请在图上拖拽出框以补录漏检（或按住 Alt 拖拽）"));
}

void DefectPanel::onEditBox() {
    if (!requireSelection()) return;
    const std::optional<QVariantMap> defect = currentDefect();
    if (!defect.has_value()) return;

    bool accepted = false;
    const double x1 = QInputDialog::getDouble(this, tr("编辑框坐标"),
                                              QStringLiteral("左上 X（原图像素）"),
                                              defectBox(*defect).xMin, 0, 100000, 2, &accepted);
    if (!accepted) return;
    const double y1 = QInputDialog::getDouble(this, tr("编辑框坐标"),
                                              QStringLiteral("左上 Y（原图像素）"),
                                              defectBox(*defect).yMin, 0, 100000, 2, &accepted);
    if (!accepted) return;
    const double x2 = QInputDialog::getDouble(this, tr("编辑框坐标"),
                                              QStringLiteral("右下 X（原图像素）"),
                                              defectBox(*defect).xMax, 0, 100000, 2, &accepted);
    if (!accepted) return;
    const double y2 = QInputDialog::getDouble(this, tr("编辑框坐标"),
                                              QStringLiteral("右下 Y（原图像素）"),
                                              defectBox(*defect).yMax, 0, 100000, 2, &accepted);
    if (!accepted) return;

    if (x2 <= x1 || y2 <= y1) {
        QMessageBox::warning(this, tr("坐标非法"),
                             QStringLiteral("右下角必须大于左上角。"));
        return;
    }

    try {
        // ⚠️ 必须把 box 一起传给 modifyDefect —— 它会在记日志时把
        //    坐标差异写进 before/after JSON。若分两次调用（先改字段
        //    再改框），审计记录里会缺这一项，事后无法还原谁挪的框。
        repo_->modifyDefect(defectId(*defect), QString(), std::nullopt, std::nullopt,
                            DefectBox{x1, y1, x2, y2}, QStringLiteral("手工校正框坐标"),
                            operatorName());
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("保存失败"),
                             QString::fromUtf8(error.what()));
        return;
    }
    afterChange();
}

void DefectPanel::onConfirmReview() {
    if (imageId_ <= 0 || record_.isEmpty()) {
        emit statusMessage(tr("请先选择一张影像"));
        return;
    }
    const QString grade = this->grade();

    QVariantMap fields;
    fields.insert(QStringLiteral("quality_grade"), grade);
    fields.insert(QStringLiteral("detect_status"), QString::fromLatin1(STATUS_REVIEWED));
    fields.insert(QStringLiteral("reviewed_at"), QDateTime::currentDateTime().toString(
                                                   Qt::ISODate));
    fields.insert(QStringLiteral("inspector"), operatorName());

    try {
        repo_->updateImage(imageId_, fields);
    } catch (const std::exception& error) {
        QMessageBox::warning(this, tr("评定失败"),
                             QString::fromUtf8(error.what()));
        return;
    }
    record_ = repo_->getImage(imageId_);
    refreshTable();
    emit gradeConfirmed();
    emit statusMessage(tr("已确认评定：%1").arg(grade));
}

void DefectPanel::updateGradeSuggestion() {
    if (imageId_ <= 0 || repo_ == nullptr) {
        labelGradeSuggest_->clear();
        return;
    }
    try {
        // judgeImage 只在内存里算，**不落库** —— 等级要人工点确认才算数。
        const JudgementResult judged = repo_->judgeImage(imageId_);
        labelGradeSuggest_->setText(tr("<b>%1</b>").arg(judged.grade));
    } catch (const std::exception& error) {
        // 没选评定配置时判定会抛异常。说清原因而不是静默清空 ——
        // 用户会以为「规则没命中」，其实是「没配规则」。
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
    reloadDefects();
    emit defectsChanged();
}

void DefectPanel::onCalibrate() {
    if (imageId_ <= 0) {
        emit statusMessage(tr("请先选择一张影像"));
        return;
    }
    emit calibrateRequested();
}

void DefectPanel::onImport() { emit importRequested(); }
void DefectPanel::onExport() { emit exportRequested(); }
void DefectPanel::onChangelog() { emit changelogRequested(); }

// -- 画布交互的落库入口 -------------------------------------------------------
// 这三个函数是**唯一**把「画布上的动作」变成数据库变更的地方。放在这里
// 而不是 ReviewPage，是为了守住一条规矩：Repository 的写操作只从
// DefectPanel 发起，页面本身不碰 SQL、不直接调 Repository 的写方法。

bool DefectPanel::moveDefect(int index, const dr::DefectOverlay& viewRect,
                             const QString& reason) {
    if (repo_ == nullptr || index < 0 || index >= defects_.size()) return false;

    const std::optional<QVariantMap> defect = defects_.at(index);
    if (!defect.has_value() || defectDeleted(*defect)) return false;

    // ⚠️ 必须反算回数据层坐标。DB 里存的一直是**原始图像坐标**，
    //    而用户是在当前视图（可能已旋转 / 镜像）上拖的。
    const dr::DefectOverlay inDataSpace =
        viewToDataSpace(viewRect, quarterTurns_, flipHorizontal_, flipVertical_);

    DefectBox box;
    box.xMin = std::min(inDataSpace.cornerA.x(), inDataSpace.cornerB.x());
    box.yMin = std::min(inDataSpace.cornerA.y(), inDataSpace.cornerB.y());
    box.xMax = std::max(inDataSpace.cornerA.x(), inDataSpace.cornerB.x());
    box.yMax = std::max(inDataSpace.cornerA.y(), inDataSpace.cornerB.y());

    // 拖动后可能与原框完全重合 —— 那不是变更，别写一条无意义的审计记录。
    if (box == defectBox(*defect)) return false;
    if (box.xMax - box.xMin <= 0.0 || box.yMax - box.yMin <= 0.0) {
        emit statusMessage(tr("框已退化为零面积，未保存"));
        return false;
    }

    try {
        // box 必须与其它字段**同批**传入 —— modifyDefect 会在记日志时把
        // 坐标差异写进 before/after JSON。分两次调用审计链就缺了这一项，
        // 事后无法还原是谁挪的框。
        repo_->modifyDefect(defectId(*defect), QString(), std::optional<int>(),
                            std::optional<bool>(), box,
                            reason.isEmpty() ? QStringLiteral("拖拽校正框位置") : reason,
                            operatorName());
    } catch (const std::exception& error) {
        emit statusMessage(
            QStringLiteral("移动框失败：%1").arg(QString::fromUtf8(error.what())));
        return false;
    }

    reloadDefects();
    emit defectsChanged();
    emit statusMessage(tr("已更新框位置（%1, %2）→（%3, %4）")
                           .arg(box.xMin, 0, 'f', 0)
                           .arg(box.yMin, 0, 'f', 0)
                           .arg(box.xMax, 0, 'f', 0)
                           .arg(box.yMax, 0, 'f', 0));
    return true;
}

bool DefectPanel::deleteDefectAt(int index, const QString& reason) {
    if (repo_ == nullptr || index < 0 || index >= defects_.size()) return false;
    const std::optional<QVariantMap> defect = defects_.at(index);
    if (!defect.has_value() || defectDeleted(*defect)) return false;

    try {
        repo_->deleteDefect(defectId(*defect), reason, operatorName());
    } catch (const std::exception& error) {
        emit statusMessage(tr("删除失败：%1").arg(QString::fromUtf8(error.what())));
        return false;
    }

    reloadDefects();
    emit defectsChanged();
    emit statusMessage(
        QStringLiteral("已删除「%1」（可在变更历史中恢复）").arg(defectClassName(*defect)));
    return true;
}

bool DefectPanel::restoreDefectAt(int index, const QString& reason) {
    if (repo_ == nullptr || index < 0 || index >= defects_.size()) return false;
    const std::optional<QVariantMap> defect = defects_.at(index);
    if (!defect.has_value() || !defectDeleted(*defect)) return false;

    try {
        repo_->restoreDefect(defectId(*defect), reason, operatorName());
    } catch (const std::exception& error) {
        emit statusMessage(tr("恢复失败：%1").arg(QString::fromUtf8(error.what())));
        return false;
    }

    reloadDefects();
    emit defectsChanged();
    emit statusMessage(tr("已恢复「%1」").arg(defectClassName(*defect)));
    return true;
}

qint64 DefectPanel::addDefect(const QString& className, const dr::DefectOverlay& viewBox,
                              const QString& comment) {
    if (repo_ == nullptr || imageId_ <= 0) return 0;

    const dr::DefectOverlay inDataSpace =
        viewToDataSpace(viewBox, quarterTurns_, flipHorizontal_, flipVertical_);

    DefectBox box;
    box.xMin = std::min(inDataSpace.cornerA.x(), inDataSpace.cornerB.x());
    box.yMin = std::min(inDataSpace.cornerA.y(), inDataSpace.cornerB.y());
    box.xMax = std::max(inDataSpace.cornerA.x(), inDataSpace.cornerB.x());
    box.yMax = std::max(inDataSpace.cornerA.y(), inDataSpace.cornerB.y());
    if (box.xMax <= box.xMin || box.yMax <= box.yMin) return 0;

    try {
        const qint64 id = repo_->addManualDefect(
            imageId_, className.isEmpty() ? QStringLiteral("未分类") : className, box,
            std::optional<double>(), std::optional<int>(), std::optional<bool>(),
            comment.isEmpty() ? QStringLiteral("复核补录漏检") : comment, operatorName());
        repo_->refreshDefectCount(imageId_);
        reloadDefects();
        emit defectsChanged();
        emit statusMessage(tr("已补录漏检：%1").arg(className));
        return id;
    } catch (const std::exception& error) {
        emit statusMessage(tr("新增失败：%1").arg(QString::fromUtf8(error.what())));
        return 0;
    }
}


}  // namespace weld