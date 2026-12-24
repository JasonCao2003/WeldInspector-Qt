#pragma once

#include <QIcon>
#include <QKeySequence>
#include <QString>

#include "dr/ui/IconFactory.h"

class QAction;
class QActionGroup;
class QToolBar;
class QWidget;

namespace weld::dr {

class ToolBarBuilder {
public:
    struct ViewActions {
        QAction* fitInView = nullptr;
        QAction* reset = nullptr;
        QAction* increaseContrast = nullptr;
        QAction* decreaseContrast = nullptr;
        QAction* invert = nullptr;
        QAction* mirrorHorizontal = nullptr;
        QAction* rotateCcw = nullptr;
        QAction* rotateCw = nullptr;
        QAction* dicomTagInfo = nullptr;
        QAction* saveAs = nullptr;

        int count() const { return 10; }
    };

    struct ToolActions {
        QAction* pan = nullptr;
        QAction* reviewBox = nullptr;
        QAction* ruler = nullptr;

        int count() const { return 3; }
    };

    struct Actions {
        ViewActions view;
        ToolActions tool;

        QActionGroup* toolGroup = nullptr;

        int count() const { return view.count() + tool.count(); }
    };

    // 装配工具栏
    static QList<QToolBar*> build(QWidget* owner, QWidget* parent, Actions* out);

    // 图标资源缺失时的兜底图标
    static QIcon fallbackIcon(QIcon preferred, const QString& name);

    // 用当前调色板重新渲染工具栏图标（切主题后调用）
    static void refreshIcons(QToolBar* bar, const QWidget* paletteSource);

private:
    // 必须是不变的 ASCII，不能用 text —— 而用户的快捷键设置是按 id
    static QAction* addAction(QToolBar* bar, const QString& id, const QString& text,
                              const QString& tip, IconFactory::Glyph glyph,
                              const QKeySequence& shortcut);
};

}