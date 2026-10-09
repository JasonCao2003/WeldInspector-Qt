// 快捷键注册与自定义（Prompt §4.3 / §八 M7）。
//
// 职责有三件，且**只有**这三件：
//   1. 收集全部可自定义的 QAction，记住它们出厂时的默认快捷键；
//   2. 从 QSettings 读用户覆盖并套用；把用户的改动存回去；
//   3. 检出**快捷键冲突**并交给界面显示。
//
// ⚠️ 为什么需要它，而不是让各控件自己 setShortcut：
//    * 用户改了快捷键之后要能**恢复默认** —— 没有集中记录，就没人知道
//      默认值是多少。
//    * 冲突必须能被发现。两个动作绑同一个键时 Qt 不报错，只是其中一个
//      **永远不会触发**；用户会以为「这个按钮坏了」。这种问题在界面上
//      完全看不出来，只能靠主动检测。
//
// ⚠️ 键的名字一律用 QAction 的 `objectName`，**不能用 text**：text 是可
//    翻译的，切一次语言所有键名就全变了，用户的设置会一夜之间失效。
#pragma once

#include <QHash>
#include <QKeySequence>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>

#include <optional>

class QAction;

namespace weld {

/// 快捷键注册表。
///
/// 不持有 QAction 的所有权 —— 那些动作挂在工具栏 / 菜单上。
class ShortcutManager : public QObject {
    Q_OBJECT

public:
    explicit ShortcutManager(QObject* parent = nullptr);

    /// 注册一个可自定义的动作。
    ///
    /// @param action 目标动作；objectName 必须**已经设好且稳定**（见文件头）。
    ///        已注册过的同名动作会被忽略（不会覆盖默认值）。
    /// @return 是否注册成功（objectName 为空则失败）。
    bool registerAction(QAction* action);

    /// 全部已注册的动作 id，按注册顺序。
    QStringList actionIds() const;

    /// 动作的显示名（取 QAction::text()；可能随语言变化，只用于界面展示）。
    QString displayName(const QString& id) const;

    /// 该动作的当前快捷键。
    QKeySequence current(const QString& id) const;
    /// 出厂默认快捷键。
    QKeySequence defaultSequence(const QString& id) const;

    /// 该动作是否允许自定义。
    ///
    /// ⚠️ 有些键**不可改**：`Esc`（取消一切模态）、`Space`（拖动画布的
    ///    临时修饰）、方向键这类被多处复用的键。放开它们会让用户
    ///    把退路改没 —— 界面上就再也退不出来了。
    bool isCustomizable(const QString& id) const;

    /// 改为新快捷键。
    /// @return 实际是否变化。
    bool setSequence(const QString& id, const QKeySequence& sequence);

    /// 检出冲突：同一个按键被多个动作占用。
    ///
    /// @return id → 冲突对方的显示名列表（无冲突的 id 不出现在结果里）。
    ///
    /// ⚠️ 只报**当前生效**的冲突。空快捷键（故意不绑定）不算冲突。
    QHash<QString, QStringList> conflicts() const;

    /// 把全部动作恢复出厂默认。
    void resetToDefaults();

    /// 从 QSettings 读用户覆盖并套用。启动时调一次。
    void load();

    /// 把当前设置写进 QSettings。
    void save() const;

private:
    struct Entry {
        QAction* action = nullptr;
        QKeySequence factoryDefault;
        bool customizable = true;
    };

    QMap<QString, Entry> entries_;

    /// 「不可自定义」的出厂快捷键，按 QKeySequence 的字符串形态匹配。
    ///
    /// 用形态而不是 action id：同一个键可能被多个动作共用，逐个列 id
    /// 一定会漏。这里拦住的是**键本身**。
    static bool isReservedKey(const QKeySequence& sequence);
};

}  // namespace weld