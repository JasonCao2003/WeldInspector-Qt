#pragma once

#include <QMessageBox>
#include <QPushButton>
#include <QString>
#include <QWidget>

namespace weld {

// 中文「是 / 否」确认框
inline QMessageBox::StandardButton confirmYesNo(
    QWidget* parent, const QString& title, const QString& text,
    QMessageBox::StandardButton defaultButton = QMessageBox::StandardButton::NoButton) {
    QMessageBox box(QMessageBox::Question, title, text, QMessageBox::NoButton, parent);
    QPushButton* yes = box.addButton(QStringLiteral("是"), QMessageBox::YesRole);
    QPushButton* no = box.addButton(QStringLiteral("否"), QMessageBox::NoRole);
    if (defaultButton == QMessageBox::StandardButton::Yes) {
        box.setDefaultButton(yes);
    } else if (defaultButton == QMessageBox::StandardButton::No) {
        box.setDefaultButton(no);
    }
    box.setEscapeButton(no);
    box.exec();
    return box.clickedButton() == yes ? QMessageBox::StandardButton::Yes
                                      : QMessageBox::StandardButton::No;
}

}
