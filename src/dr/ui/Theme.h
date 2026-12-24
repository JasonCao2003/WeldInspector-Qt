#pragma once

#include <QColor>
#include <QPalette>
#include <QString>

class QApplication;

namespace weld::dr {

class Theme {
public:
    struct Dark {
        static constexpr const char* kWindow = "#1E1E1E";
        static constexpr const char* kPanel = "#252526";
        static constexpr const char* kCanvas = "#000000";
        static constexpr const char* kBorder = "#3C3C3C";
        static constexpr const char* kText = "#D4D4D4";
        static constexpr const char* kAccent = "#2563EB";
        static constexpr const char* kAccentHover = "#3B82F6";
        static constexpr const char* kAccentText = "#FFFFFF";
        static constexpr const char* kSelection = "#094771";
        static constexpr const char* kDisabled = "#6A6A6A";
        static constexpr const char* kTooltipBg = "#252526";
        static constexpr const char* kTooltipText = "#D4D4D4";
    };

    struct Light {
        static constexpr const char* kWindow = "#F4F4F5";
        static constexpr const char* kPanel = "#FFFFFF";
        static constexpr const char* kBorder = "#C9C9C9";
        static constexpr const char* kText = "#1E1E1E";
        static constexpr const char* kAccent = "#2563EB";
        static constexpr const char* kAccentHover = "#1D4ED8";
        static constexpr const char* kAccentText = "#FFFFFF";
        static constexpr const char* kSelection = "#BBD9FF";
        static constexpr const char* kDisabled = "#9AA0A6";
        static constexpr const char* kTooltipBg = "#FFFFFF";
        static constexpr const char* kTooltipText = "#1E1E1E";
    };

    struct Canvas {
        static constexpr const char* kCrosshair = "#7F7F7F";
        static constexpr const char* kOverlayBg = "#B0000000";
        static constexpr const char* kOverlayText = "#FFFFFF";
        static constexpr const char* kEmptyHint = "#808080";
        static constexpr const char* kSelection = "#00E5FF";
    };

    // 构造调色板
    static QPalette darkPalette();
    static QPalette lightPalette();

    // 与调色板配套的 QSS
    static QString darkStyleSheet();
    static QString lightStyleSheet();

    // 应用主题（调色板 + QSS），并记住当前是深色还是浅色
    static void apply(QApplication& app, bool dark);

    // 兼容旧调用：应用深色
    static void applyDark(QApplication& app) { apply(app, true); }
    // 一次性应用深色（推荐在 main() 里、建任何控件之前调一次）
    static void installDark(QApplication& app) { apply(app, true); }


    // 当前是否深色
    static bool isDark();

    // 强调色的 hover（快捷键冲突高亮等）
    static QColor accentHover();
    // 禁用态文字色
    static QColor disabled();
    // 面板色
    static QColor panel();
};

}
