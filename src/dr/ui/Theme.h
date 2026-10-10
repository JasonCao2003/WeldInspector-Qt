// 深色 / 浅色主题：QPalette + QSS。
//
// 全部颜色集中在这里（Prompt §七），**业务代码一律不许写颜色字面量**。
// 评审员在暗环境读片，界面光污染会直接影响缺陷判读 —— 所以画布必须纯黑
// (#000000)，面板用低亮度深灰，只有强调色/选中态带一点蓝。
//
// 浅色主题供明亮环境使用；画布仍保持纯黑（读片需要）。
//
// 本类属 ui 层，但**不依赖任何具体控件**，所以可以被单测直接调用校验。
#pragma once

#include <QColor>
#include <QPalette>
#include <QString>

class QApplication;

namespace weld::dr {

/// 深色 / 浅色两套主题。
class Theme {
public:
    /// 颜色常量。深色主题取自 Prompt §七的截图取色。
    struct Dark {
        static constexpr const char* kWindow = "#1E1E1E";      ///< 主背景
        static constexpr const char* kPanel = "#252526";       ///< 面板
        static constexpr const char* kCanvas = "#000000";      ///< 画布（纯黑）
        static constexpr const char* kBorder = "#3C3C3C";      ///< 边框
        static constexpr const char* kText = "#D4D4D4";        ///< 正文
        static constexpr const char* kAccent = "#2563EB";      ///< 强调 / 主按钮
        static constexpr const char* kAccentHover = "#3B82F6";
        static constexpr const char* kAccentText = "#FFFFFF";
        static constexpr const char* kSelection = "#094771";   ///< 选中态
        static constexpr const char* kDisabled = "#6A6A6A";
        static constexpr const char* kTooltipBg = "#252526";
        static constexpr const char* kTooltipText = "#D4D4D4";
    };

    /// 浅色主题（明亮环境）。画布仍用 Dark::kCanvas 的纯黑 —— 读片需要。
    struct Light {
        static constexpr const char* kWindow = "#F4F4F5";      ///< 主背景
        static constexpr const char* kPanel = "#FFFFFF";       ///< 面板
        static constexpr const char* kBorder = "#C9C9C9";      ///< 边框
        static constexpr const char* kText = "#1E1E1E";        ///< 正文
        static constexpr const char* kAccent = "#2563EB";      ///< 强调 / 主按钮
        static constexpr const char* kAccentHover = "#1D4ED8";
        static constexpr const char* kAccentText = "#FFFFFF";
        static constexpr const char* kSelection = "#BBD9FF";   ///< 选中态
        static constexpr const char* kDisabled = "#9AA0A6";
        static constexpr const char* kTooltipBg = "#FFFFFF";
        static constexpr const char* kTooltipText = "#1E1E1E";
    };

    /// 画布专用色（不属于 palette —— 画布由 ImageCanvas 自绘，且**与主题无关**：读片要纯黑底）。
    struct Canvas {
        static constexpr const char* kCrosshair = "#7F7F7F";  ///< 十字光标 1px
        static constexpr const char* kOverlayBg = "#B0000000";  ///< 左上角信息底
        static constexpr const char* kOverlayText = "#FFFFFF";
        static constexpr const char* kEmptyHint = "#808080";
        static constexpr const char* kSelection = "#00E5FF";    ///< 标注默认色
    };

    /// 构造调色板。
    static QPalette darkPalette();
    static QPalette lightPalette();

    /// 与调色板配套的 QSS。
    ///
    /// QSS 只覆盖「调色板管不到」的视觉：边框、圆角、选中态背景、
    /// 工具栏分组间距、深色滚动条。**颜色一律引用本类的常量**，
    /// 不在这里另写字面量。
    static QString darkStyleSheet();
    static QString lightStyleSheet();

    /// 应用主题（调色板 + QSS），并记住当前是深色还是浅色。
    static void apply(QApplication& app, bool dark);

    /// 兼容旧调用：应用深色。
    static void applyDark(QApplication& app) { apply(app, true); }
    /// 一次性应用深色（推荐在 main() 里、建任何控件之前调一次）。
    static void installDark(QApplication& app) { apply(app, true); }

    // -- 当前主题的自绘颜色（QPalette / QSS 管不到的地方用）------------------

    /// 当前是否深色。
    static bool isDark();

    /// 强调色的 hover（快捷键冲突高亮等）。
    static QColor accentHover();
    /// 禁用态文字色。
    static QColor disabled();
    /// 面板色。
    static QColor panel();
};

}  // namespace weld::dr
