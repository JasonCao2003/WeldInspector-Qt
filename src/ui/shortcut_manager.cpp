#include "ui/shortcut_manager.h"

#include <QAction>
#include <QCoreApplication>
#include <QHash>
#include <QKeySequence>
#include <QMap>
#include <QRegularExpression>
#include <QVariant>
#include <QSettings>

namespace weld {
namespace {

constexpr const char* kSettingsPrefix = "shortcuts/";

}  // namespace

ShortcutManager::ShortcutManager(QObject* parent) : QObject(parent) {}

bool ShortcutManager::isReservedKey(const QKeySequence& sequence) {
    if (sequence.isEmpty()) return false;

    // 用 PortableText 归一化再比 —— 同一个键在不同平台上可能写成
    // 不同形式（`Esc` / `Escape`），逐字符串比会漏。
    //
    // ⚠️ 这几个键不放开，理由是它们都是**退路**：
    //    Esc    —— 取消标定 / 关对话框。改掉之后模态状态退不出来。
    //    Space  —— 「拖动画布」的临时修饰，画布代码里按空格判断。
    //    方向键 —— 表格与列表的键盘导航，抢掉会让列表没法用键盘走。
    const QKeySequence escaped(Qt::Key_Escape);
    if (sequence == escaped) return true;

    // 单个方向键 / 空格 / Tab / 回车：不区分修饰符，这些组合到处都是，
    // 逐个枚举不如按「裸键」判定。
    const int count = sequence.count();
    for (int i = 0; i < count; ++i) {
        const int key = sequence[i].key();
        const Qt::KeyboardModifiers modifiers = sequence[i].keyboardModifiers();
        if (modifiers != Qt::NoModifier &&
            modifiers != Qt::KeypadModifier) {
            continue;  ///< 带修饰符的组合通常是安全的
        }
        switch (key) {
            case Qt::Key_Escape:
            case Qt::Key_Space:
            case Qt::Key_Tab:
            case Qt::Key_Backtab:
            case Qt::Key_Return:
            case Qt::Key_Enter:
            case Qt::Key_Up:
            case Qt::Key_Down:
            case Qt::Key_Left:
            case Qt::Key_Right:
            case Qt::Key_Home:
            case Qt::Key_End:
            case Qt::Key_PageUp:
            case Qt::Key_PageDown:
                return true;
            default:
                break;
        }
    }
    return false;
}

bool ShortcutManager::registerAction(QAction* action) {
    if (action == nullptr) return false;
    const QString id = action->objectName();
    // objectName 为空就没法稳定寻址 —— 宁可注册失败，也不要拿 text 当键
    // （text 会随语言变）。
    if (id.isEmpty()) return false;

    // 同名只认第一次。重复注册时若覆盖 factoryDefault，先注册的那份
    // 默认值就丢了，「恢复默认」会恢复成后注册的那个。
    if (entries_.contains(id)) return false;

    Entry entry;
    entry.action = action;
    // ⚠️ 出厂默认要在**任何用户覆盖之前**抓。晚了记下的就是用户改过的值，
    //    「恢复默认」会变成「恢复成上次改的样子」。
    entry.factoryDefault = action->shortcut();
    entry.customizable = !isReservedKey(entry.factoryDefault);
    entries_.insert(id, entry);
    return true;
}

QStringList ShortcutManager::actionIds() const { return entries_.keys(); }

QString ShortcutManager::displayName(const QString& id) const {
    const auto it = entries_.constFind(id);
    if (it == entries_.constEnd() || it->action == nullptr) return id;
    QString text = it->action->text();
    // 中文名后面常带 "(&F)" 这类助记符，展示时去掉。
    text.remove(QRegularExpression(QStringLiteral("\\s*[\\(（]&?\\w[\\)）]$")));
    text.remove(QLatin1Char('&'));
    return text.isEmpty() ? id : text;
}

QKeySequence ShortcutManager::current(const QString& id) const {
    const auto it = entries_.constFind(id);
    if (it == entries_.constEnd() || it->action == nullptr) return {};
    return it->action->shortcut();
}

QKeySequence ShortcutManager::defaultSequence(const QString& id) const {
    const auto it = entries_.constFind(id);
    return it == entries_.constEnd() ? QKeySequence{} : it->factoryDefault;
}

bool ShortcutManager::isCustomizable(const QString& id) const {
    const auto it = entries_.constFind(id);
    return it == entries_.constEnd() ? false : it->customizable;
}

bool ShortcutManager::setSequence(const QString& id, const QKeySequence& sequence) {
    const auto it = entries_.find(id);
    if (it == entries_.end() || it->action == nullptr) return false;
    if (!it->customizable) return false;
    if (it->action->shortcut() == sequence) return false;

    // ⚠️ 快捷键的生效范围必须是 WidgetWithChildrenShortcut，不能是默认的
    //    WindowShortcut：后者会让「在属性面板的备注框里按 Ctrl+R」触发工具栏的
    //    「恢复原图」，把正在看的那张图的窗宽窗位全清掉。
    it->action->setShortcut(sequence);
    it->action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    return true;
}

QHash<QString, QStringList> ShortcutManager::conflicts() const {
    // 先按「键 → 占用它的 id 列表」归并，再看哪些键被多个动作占着。
    QHash<QString, QStringList> bySequence;
    for (auto it = entries_.constBegin(); it != entries_.constEnd(); ++it) {
        if (it->action == nullptr) continue;
        const QKeySequence sequence = it->action->shortcut();
        if (sequence.isEmpty()) continue;  ///< 故意不绑定，不算冲突

        // ⚠️ 用 PortableText 而不是 toString()：后者带平台特有的显示形式，
        //    同一个键在 Windows 与 Linux 上可能不同，会让冲突检测在
        //    一个平台上有效、在另一个平台上漏报。
        bySequence[sequence.toString(QKeySequence::PortableText)] << it.key();
    }

    QHash<QString, QStringList> result;
    for (auto it = bySequence.constBegin(); it != bySequence.constEnd(); ++it) {
        if (it.value().size() < 2) continue;
        for (const QString& id : it.value()) {
            QStringList others;
            for (const QString& other : it.value()) {
                if (other != id) others << displayName(other);
            }
            result.insert(id, others);
        }
    }
    return result;
}

void ShortcutManager::resetToDefaults() {
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->action == nullptr) continue;
        it->action->setShortcut(it->factoryDefault);
    }
}

void ShortcutManager::load() {
    QSettings settings;
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->action == nullptr || !it->customizable) continue;

        const QVariant stored = settings.value(QString::fromLatin1(kSettingsPrefix) + it.key());
        if (!stored.isValid()) continue;

        // ⚠️ 空字符串是**有意义**的：用户可以把某个快捷键设为「无」。
        //    直接 `if (text.isEmpty()) continue;` 会让「取消绑定」没法保存。
        const QString text = stored.toString();
        const QKeySequence sequence = text.isEmpty() ? QKeySequence()
                                                     : QKeySequence::fromString(
                                                           text, QKeySequence::PortableText);
        it->action->setShortcut(sequence);
        it->action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    }
}

void ShortcutManager::save() const {
    QSettings settings;
    for (auto it = entries_.constBegin(); it != entries_.constEnd(); ++it) {
        if (!it->customizable) continue;
        const QString key = QString::fromLatin1(kSettingsPrefix) + it.key();
        const QKeySequence sequence = it->action != nullptr ? it->action->shortcut()
                                                            : QKeySequence();
        // 与出厂默认相同就删掉这条 —— 用户没改过的东西不该占设置文件，
        // 否则以后发布新默认值时，老用户会被旧值钉住。
        if (sequence == it->factoryDefault) {
            settings.remove(key);
            continue;
        }
        settings.setValue(key, sequence.toString(QKeySequence::PortableText));
    }
}

}  // namespace weld