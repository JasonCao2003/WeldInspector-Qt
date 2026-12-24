#pragma once

#include <QDialog>
#include <QInputDialog>
#include <QLineEdit>
#include <QString>
#include <QStringList>
#include <QWidget>

namespace weld {

inline QString inputText(QWidget* parent, const QString& title, const QString& label,
                         QLineEdit::EchoMode echo, const QString& text, bool* ok) {
    QInputDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.setLabelText(label);
    dialog.setTextValue(text);
    dialog.setTextEchoMode(echo);
    dialog.setOkButtonText(QStringLiteral("确认"));
    dialog.setCancelButtonText(QStringLiteral("取消"));
    const bool accepted = dialog.exec() == QDialog::Accepted;
    if (ok) *ok = accepted;
    return accepted ? dialog.textValue() : QString();
}

inline QString inputItem(QWidget* parent, const QString& title, const QString& label,
                         const QStringList& items, int current, bool editable, bool* ok) {
    QInputDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.setLabelText(label);
    dialog.setComboBoxItems(items);
    dialog.setComboBoxEditable(editable);
    dialog.setTextEchoMode(QLineEdit::Normal);
    dialog.setOkButtonText(QStringLiteral("确认"));
    dialog.setCancelButtonText(QStringLiteral("取消"));
    if (current >= 0 && current < items.size()) dialog.setTextValue(items.at(current));
    const bool accepted = dialog.exec() == QDialog::Accepted;
    if (ok) *ok = accepted;
    return accepted ? dialog.textValue() : QString();
}

inline int inputInt(QWidget* parent, const QString& title, const QString& label, int value,
                    int min, int max, int step = 1, bool* ok = nullptr) {
    QInputDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.setLabelText(label);
    dialog.setIntValue(value);
    dialog.setIntRange(min, max);
    dialog.setIntStep(step);
    dialog.setOkButtonText(QStringLiteral("确认"));
    dialog.setCancelButtonText(QStringLiteral("取消"));
    const bool accepted = dialog.exec() == QDialog::Accepted;
    if (ok) *ok = accepted;
    return accepted ? dialog.intValue() : value;
}

inline double inputDouble(QWidget* parent, const QString& title, const QString& label,
                          double value, double min, double max, int decimals, bool* ok) {
    QInputDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.setLabelText(label);
    dialog.setDoubleValue(value);
    dialog.setDoubleRange(min, max);
    dialog.setDoubleDecimals(decimals);
    dialog.setOkButtonText(QStringLiteral("确认"));
    dialog.setCancelButtonText(QStringLiteral("取消"));
    const bool accepted = dialog.exec() == QDialog::Accepted;
    if (ok) *ok = accepted;
    return accepted ? dialog.doubleValue() : value;
}

}
