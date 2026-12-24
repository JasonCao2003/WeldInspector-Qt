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

}

ShortcutManager::ShortcutManager(QObject* parent) : QObject(parent) {}

bool ShortcutManager::isReservedKey(const QKeySequence& sequence) {
    if (sequence.isEmpty()) return false;

    const QKeySequence escaped(Qt::Key_Escape);
    if (sequence == escaped) return true;

    const int count = sequence.count();
    for (int i = 0; i < count; ++i) {
        const int key = sequence[i].key();
        const Qt::KeyboardModifiers modifiers = sequence[i].keyboardModifiers();
        if (modifiers != Qt::NoModifier &&
            modifiers != Qt::KeypadModifier) {
            continue;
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
    if (id.isEmpty()) return false;

    if (entries_.contains(id)) return false;

    Entry entry;
    entry.action = action;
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

    it->action->setShortcut(sequence);
    it->action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    return true;
}

QHash<QString, QStringList> ShortcutManager::conflicts() const {
    QHash<QString, QStringList> bySequence;
    for (auto it = entries_.constBegin(); it != entries_.constEnd(); ++it) {
        if (it->action == nullptr) continue;
        const QKeySequence sequence = it->action->shortcut();
        if (sequence.isEmpty()) continue;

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
        if (sequence == it->factoryDefault) {
            settings.remove(key);
            continue;
        }
        settings.setValue(key, sequence.toString(QKeySequence::PortableText));
    }
}

}