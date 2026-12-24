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

class ShortcutManager : public QObject {
    Q_OBJECT

public:
    explicit ShortcutManager(QObject* parent = nullptr);

    // 注册一个可自定义的动作
    bool registerAction(QAction* action);

    // 全部已注册的动作 id，按注册顺序
    QStringList actionIds() const;

    // 动作的显示名（取 QAction::text()；可能随语言变化，只用于界面展示）
    QString displayName(const QString& id) const;

    // 该动作的当前快捷键
    QKeySequence current(const QString& id) const;
    // 出厂默认快捷键
    QKeySequence defaultSequence(const QString& id) const;

    // 该动作是否允许自定义
    bool isCustomizable(const QString& id) const;

    // 改为新快捷键
    bool setSequence(const QString& id, const QKeySequence& sequence);

    // 检出冲突：同一个按键被多个动作占用
    QHash<QString, QStringList> conflicts() const;

    // 把全部动作恢复出厂默认
    void resetToDefaults();

    // 从 QSettings 读用户覆盖并套用
    void load();

    // 把当前设置写进 QSettings
    void save() const;

private:
    struct Entry {
        QAction* action = nullptr;
        QKeySequence factoryDefault;
        bool customizable = true;
    };

    QMap<QString, Entry> entries_;

    // 「不可自定义」的出厂快捷键，按 QKeySequence 的字符串形态匹配
    static bool isReservedKey(const QKeySequence& sequence);
};

}