#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

#include <optional>

class QComboBox;

namespace weld {

class DefectEditDialog : public QDialog {
    Q_OBJECT

public:
    enum class Action {
        kNone,
        kSave,
        kDelete,
        kRestore,
    };

    struct Initial {
        QString className;
        std::optional<int> severity;
        std::optional<bool> overLimit;
        QString source;
    };

    // 「新增」，标题为「新增漏检」
    DefectEditDialog(const QStringList& classNames, const Initial& initial, bool deleted,
                     QWidget* parent = nullptr, bool creatingNew = false);

    Action action() const { return action_; }
    QString className() const;
    std::optional<int> severity() const;
    std::optional<bool> overLimit() const;
    QString source() const;

private:
    QComboBox* comboClass_ = nullptr;
    QComboBox* comboSeverity_ = nullptr;
    QComboBox* comboOverLimit_ = nullptr;
    QComboBox* comboSource_ = nullptr;
    Action action_ = Action::kNone;
};

}
