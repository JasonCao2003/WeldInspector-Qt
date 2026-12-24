#include "ui/review/DefectEditDialog.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "ui/defect_names.h"
#include "ui/review/DefectFields.h"

namespace weld {
namespace {

constexpr int kReviewSeverities[] = {1, 2, 3, 4};

}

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
        const QString name = initial.className;
        comboClass_->addItem(name.isEmpty() ? QStringLiteral("未分类") : defectDisplayName(name),
                             name);
    } else {
        for (const QString& name : classNames)
            comboClass_->addItem(defectDisplayName(name), name);
        const int index = comboClass_->findData(initial.className);
        if (index >= 0) {
            comboClass_->setCurrentIndex(index);
        } else if (!initial.className.isEmpty()) {
            comboClass_->addItem(defectDisplayName(initial.className), initial.className);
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
    return comboClass_ != nullptr ? comboClass_->currentData().toString().trimmed() : QString();
}

std::optional<int> DefectEditDialog::severity() const {
    if (comboSeverity_ == nullptr) return std::nullopt;
    const QVariant data = comboSeverity_->currentData();
    if (!data.isValid() || data.toInt() <= 0) return std::nullopt;
    return data.toInt();
}

std::optional<bool> DefectEditDialog::overLimit() const {
    if (comboOverLimit_ == nullptr) return std::nullopt;
    const QVariant data = comboOverLimit_->currentData();
    if (!data.isValid() || data.isNull()) return std::nullopt;
    return data.toInt() != 0;
}

QString DefectEditDialog::source() const {
    return comboSource_ != nullptr ? comboSource_->currentData().toString() : QString();
}

}
