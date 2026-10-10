// 「导出图片」时选择烧录内容的对话框（复核「另存为」+ 历史「批量导出」共用）。
//
// 需求来源：屏幕上早已不画框上文字（改用颜色区分），但**导出留痕图**是否带
// 框、是否带文字，交给用户当场决定 —— 交底图排版时两者都不要，交评片结论
// 时两者都要。
//
// ⚠️ 本对话框只回传两个布尔，不碰 ExportOptions / 不落盘。
#pragma once

#include <QDialog>

class QCheckBox;

namespace weld {

/// 导出烧录选项：是否把缺陷框画上报废图、是否同时画类别文字。
class ExportOptionsDialog : public QDialog {
    Q_OBJECT

public:
    /// @param burnOverlays 初始值：是否烧录缺陷框。
    /// @param burnText     初始值：是否同时烧录类别文字（仅在烧框时有效）。
    explicit ExportOptionsDialog(bool burnOverlays, bool burnText,
                                 QWidget* parent = nullptr);

    bool burnOverlays() const;
    bool burnText() const;

    /// 便捷入口：弹出对话框，用户点「确定」时回填两个出参并返回 true；
    /// 取消 / 关闭返回 false（调用方应放弃本次导出）。
    static bool ask(QWidget* parent, bool* burnOverlays, bool* burnText);

private:
    QCheckBox* checkBurnOverlays_ = nullptr;
    QCheckBox* checkBurnText_ = nullptr;
};

}  // namespace weld
