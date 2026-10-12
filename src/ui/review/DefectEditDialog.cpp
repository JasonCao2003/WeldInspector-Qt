#include "ui/review/DefectEditDialog.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "ui/review/DefectFields.h"

namespace weld {
namespace {

/// 缺陷等级可选值（1 最严重）。与 Web 端一致。
constexpr int kReviewSeverities[] = {1, 2, 3, 4};

}  // namespace

DefectEditDialog::DefectEditDialog(const QStringList& classNames, const Initial& initial,
                                   bool deleted, QWidget* parent, bool creatingNew)
    : QDialog(parent) {
    setWindowTitle(creatingNew ? QStringLiteral("新增漏检") : QStringLiteral("复核操作"));
    setModal(true);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(8);

    if (deleted) {
        auto* notice = new QLabel(
            QStringLiteral("该缺陷已被删除。可「恢复」，或关闭本对话框。"), this);
        notice->setWordWrap(true);
        root->addWidget(notice);
    }

    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    comboClass_ = new QComboBox(this);
    if (classNames.isEmpty()) {
        comboClass_->addItem(initial.className.isEmpty() ? QStringLiteral("未分类") : initial.className);
    } else {
        comboClass_->addItems(classNames);
        const int index = comboClass_->findText(initial.className);
        if (index >= 0) {
            comboClass_->setCurrentIndex(index);
        } else if (!initial.className.isEmpty()) {
            // 库里存的类别名不在候选里（被改名 / 模型换过）时补进去，
            // 不能让用户看到别的名字又被静默保存成候选里的第一项。
            comboClass_->addItem(initial.className);
            comboClass_->setCurrentIndex(comboClass_->count() - 1);
        }
    }
    form->addRow(QStringLiteral("缺陷类别"), comboClass_);

    comboSeverity_ = new QComboBox(this);
    comboSeverity_->addItem(QStringLiteral("未定级"), noSeverityData());
    for (int level : kReviewSeverities)
        comboSeverity_->addItem(QStringLiteral("%1级").arg(level), QVariant(level));
    if (initial.severity.has_value()) {
        const int index = comboSeverity_->findData(QVariant(*initial.severity));
        if (index >= 0) comboSeverity_->setCurrentIndex(index);
    }
    form->addRow(QStringLiteral("缺陷等级"), comboSeverity_);

    // 超标：三态。「未定级」必须读回 nullopt，不能与「否」混为一谈。
    comboOverLimit_ = new QComboBox(this);
    comboOverLimit_->addItem(QStringLiteral("未定级"), noOverLimitData());
    comboOverLimit_->addItem(QStringLiteral("是"), QVariant(1));
    comboOverLimit_->addItem(QStringLiteral("否"), QVariant(0));
    if (initial.overLimit.has_value()) {
        const int index =
            comboOverLimit_->findData(QVariant(initial.overLimit.value() ? 1 : 0));
        if (index >= 0) comboOverLimit_->setCurrentIndex(index);
    }
    form->addRow(QStringLiteral("超标"), comboOverLimit_);

    // 来源：AI / 人工 / 复核（值取 defect_result.source 的原始串）。
    comboSource_ = new QComboBox(this);
    comboSource_->addItem(QStringLiteral("人工"), QStringLiteral("MANUAL"));
    comboSource_->addItem(QStringLiteral("复核"), QStringLiteral("REVIEW"));
    comboSource_->addItem(QStringLiteral("AI"), QStringLiteral("AI"));
    {
        const int index = comboSource_->findData(initial.source);
        if (index >= 0) comboSource_->setCurrentIndex(index);
    }
    form->addRow(QStringLiteral("来源"), comboSource_);

    root->addLayout(form);

    // ⚠️ 已删除的缺陷只给「恢复」。改一条已经不在结果里的缺陷的类别，
    //    只是给审计链添乱。
    comboClass_->setEnabled(!deleted);
    comboSeverity_->setEnabled(!deleted);
    comboOverLimit_->setEnabled(!deleted);
    comboSource_->setEnabled(!deleted);

    auto* buttons = new QHBoxLayout;
    auto* save = new QPushButton(creatingNew ? QStringLiteral("新增")
                                             : QStringLiteral("保存修改"), this);
    save->setObjectName(QStringLiteral("primaryButton"));
    save->setEnabled(!deleted);
    connect(save, &QPushButton::clicked, this, [this] {
        action_ = Action::kSave;
        accept();
    });
    buttons->addWidget(save);

    // 删除 / 恢复只对**已有的**缺陷有意义；补录新缺陷时这两个按钮会误导。
    if (!creatingNew) {
        auto* remove = new QPushButton(QStringLiteral("删除误检"), this);
        remove->setEnabled(!deleted);
        connect(remove, &QPushButton::clicked, this, [this] {
            action_ = Action::kDelete;
            accept();
        });
        buttons->addWidget(remove);

        auto* restore = new QPushButton(QStringLiteral("恢复"), this);
        restore->setEnabled(deleted);
        connect(restore, &QPushButton::clicked, this, [this] {
            action_ = Action::kRestore;
            accept();
        });
        buttons->addWidget(restore);
    }

    buttons->addStretch(1);
    auto* cancel = new QPushButton(creatingNew ? QStringLiteral("取消")
                                               : QStringLiteral("关闭"), this);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    buttons->addWidget(cancel);

    root->addLayout(buttons);
}

QString DefectEditDialog::className() const {
    return comboClass_ != nullptr ? comboClass_->currentText().trimmed() : QString();
}

std::optional<int> DefectEditDialog::severity() const {
    if (comboSeverity_ == nullptr) return std::nullopt;
    const QVariant data = comboSeverity_->currentData();
    // ⚠️「未定级」是无数据条目 —— 必须转 nullopt，不能拿 0 顶替，
    //    否则「原本未定级」会被记成「已定为 0 级」。
    if (!data.isValid() || data.toInt() <= 0) return std::nullopt;
    return data.toInt();
}

std::optional<bool> DefectEditDialog::overLimit() const {
    if (comboOverLimit_ == nullptr) return std::nullopt;
    const QVariant data = comboOverLimit_->currentData();
    // ⚠️「未定级」是无数据条目 —— 必须转 nullopt，不能拿 false 顶替。
    if (!data.isValid() || data.isNull()) return std::nullopt;
    return data.toInt() != 0;
}

QString DefectEditDialog::source() const {
    return comboSource_ != nullptr ? comboSource_->currentData().toString() : QString();
}

}  // namespace weld
