#include "ui/review/DefectEditDialog.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTextEdit>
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

    textReason_ = new QTextEdit(this);
    textReason_->setPlaceholderText(QStringLiteral("复核依据，会记入变更历史"));
    textReason_->setMaximumHeight(72);
    textReason_->setPlainText(initial.reason);
    form->addRow(QStringLiteral("备注"), textReason_);

    root->addLayout(form);

    // ⚠️ 已删除的缺陷只给「恢复」。改一条已经不在结果里的缺陷的类别，
    //    只是给审计链添乱。
    comboClass_->setEnabled(!deleted);
    comboSeverity_->setEnabled(!deleted);
    textReason_->setEnabled(!deleted);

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

QString DefectEditDialog::reason() const {
    return textReason_ != nullptr ? textReason_->toPlainText().trimmed() : QString();
}

}  // namespace weld
