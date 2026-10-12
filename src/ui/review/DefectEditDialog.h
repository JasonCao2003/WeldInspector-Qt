// 复核操作对话框。两个入口共用同一个对话框：
//   * 点击画布上**已有**的缺陷 → 改类别 / 等级 / 超标 / 来源，或删除 / 恢复；
//   * 画布上**框选补录**新缺陷 → 点完框立刻弹这个（标题「新增漏检」，
//     不显示删除 / 恢复，主按钮是「新增」）。
//
// 从 DefectPanel 的「复核操作」分组抽出。抽出的原因：
//   * 右栏只保留「缺陷列表 + 质量等级」，逐条改缺陷的控件不再常驻；
//   * 点击图中的框是「要改这一条」的自然意图，弹出对话框比常驻一列
//     控件更贴近动线。
//
// ⚠️ 本对话框**不碰数据库**，只负责收集用户的选择。落库仍由 DefectPanel
//    走 Repository（defect_change_log 的审计链只认那一条路径）。
#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

#include <optional>

class QComboBox;

namespace weld {

/// 单条缺陷的复核编辑对话框。
class DefectEditDialog : public QDialog {
    Q_OBJECT

public:
    /// 用户按了哪个动作按钮。
    enum class Action {
        kNone,
        kSave,     ///< 保存（已有缺陷）或新增（补录）—— 都走 accept()
        kDelete,   ///< 删除（软删，进审计）
        kRestore,  ///< 恢复被软删的缺陷
    };

    /// 初始值。可改字段：类别 / 等级 / 超标 / 来源。
    struct Initial {
        QString className;
        std::optional<int> severity;    ///< nullopt = 未定级
        std::optional<bool> overLimit;  ///< nullopt = 未定级
        QString source;                 ///< AI / MANUAL / REVIEW
    };

    /// @param classNames 可选的缺陷类别名（取自 defect_class）。
    /// @param initial    当前缺陷的字段值。
    /// @param deleted    该缺陷是否已被软删（已删时只允许「恢复」）。
    /// @param parent     父窗口。
    /// @param creatingNew 补录新缺陷：不显示「删除误检 / 恢复」，主按钮为
    ///                    「新增」，标题为「新增漏检」。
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

}  // namespace weld
