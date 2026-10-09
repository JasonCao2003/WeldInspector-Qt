// 深色主题：QPalette + QSS。
//
// 全部颜色集中在这里（Prompt §七），**业务代码一律不许写颜色字面量**。
// 评审员在暗环境读片，界面光污染会直接影响缺陷判读 —— 所以画布必须纯黑
// (#000000)，面板用低亮度深灰，只有强调色/选中态带一点蓝。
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

    /// 浅色主题（截图未体现，作为可选项）。
    struct Light {
        static constexpr const char* kWindow = "#F3F3F3";
        static constexpr const char* kPanel = "#FFFFFF";
        static constexpr const char* kCanvas = "#1A1A1A";  ///< 画布仍偏暗：胶片底灰看着才准
        static constexpr const char* kBorder = "#C8C8C8";
        static constexpr const char* kText = "#1E1E1E";
        static constexpr const char* kAccent = "#2563EB";
        static constexpr const char* kAccentHover = "#1D4ED8";
        static constexpr const char* kAccentText = "#FFFFFF";
        static constexpr const char* kSelection = "#CCE4FF";
        static constexpr const char* kDisabled = "#A0A0A0";
        static constexpr const char* kTooltipBg = "#FFFFFF";
        static constexpr const char* kTooltipText = "#1E1E1E";
    };

    /// 画布专用色（不属于 palette —— 画布由 ImageCanvas 自绘）。
    struct Canvas {
        static constexpr const char* kCrosshair = "#7F7F7F";  ///< 十字光标 1px
        static constexpr const char* kRuler = "#5A5A5A";
        static constexpr const char* kOverlayBg = "#B0000000";  ///< 左上角信息底
        static constexpr const char* kOverlayText = "#FFFFFF";
        static constexpr const char* kEmptyHint = "#808080";
        static constexpr const char* kSelection = "#00E5FF";    ///< 标注默认色
    };

    /// 构造深色调色板。
    static QPalette darkPalette();

    /// 构造浅色调色板。
    static QPalette lightPalette();

    /// 与调色板配套的 QSS。
    ///
    /// QSS 只覆盖「调色板管不到」的视觉：边框、圆角、选中态背景、
    /// 工具栏分组间距、深色滚动条。**颜色一律引用本类的常量**，
    /// 不在这里另写字面量。
    static QString darkStyleSheet();

    /// 浅色主题 QSS。
    static QString lightStyleSheet();

    /// 全量应用主题（调色板 + QSS）。
    static void applyDark(QApplication& app);
    static void applyLight(QApplication& app);

    /// 一次性设置两套（推荐在 main() 里调一次）。
    static void installDark(QApplication& app);
    static void installLight(QApplication& app);
};

}  // namespace weld::dr