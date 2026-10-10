#include "ui/export_options_dialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QVBoxLayout>

namespace weld {

ExportOptionsDialog::ExportOptionsDialog(bool burnOverlays, bool burnText, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("导出选项"));
    setModal(true);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(8);

    auto* hint = new QLabel(
        QStringLiteral("选择是否把缺陷标注烧录到导出的图片上。\n"
           "标注 JSON 始终一并导出，不受这里影响。"),
        this);
    hint->setWordWrap(true);
    root->addWidget(hint);

    checkBurnOverlays_ = new QCheckBox(QStringLiteral("烧录缺陷框到图片上"), this);
    checkBurnOverlays_->setChecked(burnOverlays);
    root->addWidget(checkBurnOverlays_);

    checkBurnText_ = new QCheckBox(QStringLiteral("显示类别文字（框上沿）"), this);
    checkBurnText_->setChecked(burnText);
    root->addWidget(checkBurnText_);

    // ⚠️ 不烧框时文字无从谈起 —— 直接禁用，避免「勾了文字却没框」的歧义。
    checkBurnText_->setEnabled(checkBurnOverlays_->isChecked());
    connect(checkBurnOverlays_, &QCheckBox::toggled, checkBurnText_,
            &QCheckBox::setEnabled);

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);
}

bool ExportOptionsDialog::burnOverlays() const {
    return checkBurnOverlays_ != nullptr && checkBurnOverlays_->isChecked();
}

bool ExportOptionsDialog::burnText() const {
    // 没烧框就没有文字，无论复选框状态。
    return burnOverlays() && checkBurnText_ != nullptr && checkBurnText_->isChecked();
}

bool ExportOptionsDialog::ask(QWidget* parent, bool* burnOverlays, bool* burnText) {
    if (burnOverlays == nullptr || burnText == nullptr) return false;
    ExportOptionsDialog dialog(*burnOverlays, *burnText, parent);
    if (dialog.exec() != QDialog::Accepted) return false;
    *burnOverlays = dialog.burnOverlays();
    *burnText = dialog.burnText();
    return true;
}

}  // namespace weld
