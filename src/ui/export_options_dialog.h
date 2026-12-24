#pragma once

#include <QDialog>

class QCheckBox;

namespace weld {

class ExportOptionsDialog : public QDialog {
    Q_OBJECT

public:
    explicit ExportOptionsDialog(bool burnOverlays, bool burnText,
                                 QWidget* parent = nullptr);

    bool burnOverlays() const;
    bool burnText() const;

    // 便捷入口：弹出对话框，用户点「确定」时回填两个出参并返回 true
    static bool ask(QWidget* parent, bool* burnOverlays, bool* burnText);

private:
    QCheckBox* checkBurnOverlays_ = nullptr;
    QCheckBox* checkBurnText_ = nullptr;
};

}
