#include "dr/ui/Theme.h"

#include <QApplication>
#include <QHash>

namespace weld::dr {
namespace {

/// 填充 QSS 里的具名占位符。
///
/// ⚠️ **不用 QString::arg 的多参数重载。** `%(name)s` 具名占位符在多参数
///    重载里是「按**出现顺序**绑定到 %1..%N」的：加一个新占位符、或调整
///    QSS 里选择器的顺序，都会让颜色**静默串位** —— 比如 kAccent 的值被
///    填进 %(selection)s，界面上选中态变成亮蓝，没人看得出是 bug。
///    这里改用显式 replace()：名字与颜色一一对应，加错名字会留下未替换的
///    `%(xxx)s`，可以被单测立刻抓到（见 tst_dr_gui）。
QString fillStyleSheet(QString sheet, const QHash<QString, QString>& colors) {
    for (auto it = colors.constBegin(); it != colors.constEnd(); ++it) {
        sheet.replace(QStringLiteral("%(%1)s").arg(it.key()), it.value());
    }
    return sheet;
}

/// 往 QPalette 的 ColorGroup 上批量铺色。
///
/// ⚠️ 必须**所有** ColorGroup 都铺：QPalette::setColor 只改当前 group，
/// 只设 Active 的话，禁用态/高亮态（Inactive）就会用系统默认的浅色，
/// 于是「点一下按钮」整个控件闪成白色 —— 这是 Qt 主题定制最常见的坑。
void fillGroup(QPalette& palette, QPalette::ColorGroup group, const QPalette::ColorRole role,
               const QColor& color) {
    palette.setColor(group, role, color);
}

}  // namespace

QPalette Theme::darkPalette() {
    QPalette palette;

    const QColor window(Dark::kWindow);
    const QColor panel(Dark::kPanel);
    const QColor text(Dark::kText);
    const QColor border(Dark::kBorder);
    const QColor accent(Dark::kAccent);
    const QColor accentText(Dark::kAccentText);
    const QColor selection(Dark::kSelection);
    const QColor disabled(Dark::kDisabled);

    for (const QPalette::ColorGroup group : {QPalette::Active, QPalette::Inactive,
                                             QPalette::Disabled}) {
        fillGroup(palette, group, QPalette::Window, window);
        fillGroup(palette, group, QPalette::WindowText, text);
        fillGroup(palette, group, QPalette::Base, panel);
        fillGroup(palette, group, QPalette::AlternateBase, window);
        fillGroup(palette, group, QPalette::Text, text);
        fillGroup(palette, group, QPalette::Button, panel);
        fillGroup(palette, group, QPalette::ButtonText, text);
        fillGroup(palette, group, QPalette::ToolTipBase, QColor(Dark::kTooltipBg));
        fillGroup(palette, group, QPalette::ToolTipText, QColor(Dark::kTooltipText));
        fillGroup(palette, group, QPalette::Highlight, selection);
        fillGroup(palette, group, QPalette::HighlightedText, accentText);
        fillGroup(palette, group, QPalette::Link, accent);
    }

    // 禁用态单独压暗 —— 沿用上面铺好的 Disabled 组再覆盖两项即可。
    fillGroup(palette, QPalette::Disabled, QPalette::Text, disabled);
    fillGroup(palette, QPalette::Disabled, QPalette::ButtonText, disabled);
    fillGroup(palette, QPalette::Disabled, QPalette::WindowText, disabled);
    // 禁用控件的边框也要弱化，否则一排灰字配黑框看着像坏了。
    palette.setColor(QPalette::Disabled, QPalette::Mid, border);

    return palette;
}

QPalette Theme::lightPalette() {
    QPalette palette;

    const QColor window(Light::kWindow);
    const QColor panel(Light::kPanel);
    const QColor text(Light::kText);
    const QColor accent(Light::kAccent);
    const QColor accentText(Light::kAccentText);
    const QColor selection(Light::kSelection);
    const QColor disabled(Light::kDisabled);

    for (const QPalette::ColorGroup group : {QPalette::Active, QPalette::Inactive,
                                             QPalette::Disabled}) {
        fillGroup(palette, group, QPalette::Window, window);
        fillGroup(palette, group, QPalette::WindowText, text);
        fillGroup(palette, group, QPalette::Base, panel);
        fillGroup(palette, group, QPalette::AlternateBase, window);
        fillGroup(palette, group, QPalette::Text, text);
        fillGroup(palette, group, QPalette::Button, panel);
        fillGroup(palette, group, QPalette::ButtonText, text);
        fillGroup(palette, group, QPalette::ToolTipBase, QColor(Light::kTooltipBg));
        fillGroup(palette, group, QPalette::ToolTipText, QColor(Light::kTooltipText));
        fillGroup(palette, group, QPalette::Highlight, selection);
        fillGroup(palette, group, QPalette::HighlightedText, text);
        fillGroup(palette, group, QPalette::Link, accent);
    }

    fillGroup(palette, QPalette::Disabled, QPalette::Text, disabled);
    fillGroup(palette, QPalette::Disabled, QPalette::ButtonText, disabled);
    fillGroup(palette, QPalette::Disabled, QPalette::WindowText, disabled);

    return palette;
}

QString Theme::darkStyleSheet() {
    const QString sheet = QStringLiteral(R"(
QWidget {
    background-color: %(window)s;
    color: %(text)s;
}

/* ---- 分组框：右侧属性面板的「评片信息」等都靠它分区 ---- */
QGroupBox {
    border: 1px solid %(border)s;
    border-radius: 3px;
    margin-top: 10px;
    padding-top: 6px;
}
QGroupBox::title {
    subcontrol-origin: margin;
    subcontrol-position: top left;
    left: 8px;
    padding: 0 4px;
    color: %(accent)s;
}

/* ---- 工具栏：深色底 + 紧凑按钮 ---- */
QToolBar {
    background-color: %(panel)s;
    border: none;
    border-bottom: 1px solid %(border)s;
    spacing: 2px;
    padding: 2px 4px;
}
QToolBar::separator {
    background-color: %(border)s;
    width: 1px;
    margin: 4px 4px;
}
QToolButton {
    background-color: transparent;
    border: 1px solid transparent;
    border-radius: 3px;
    padding: 2px;
}
QToolButton:hover {
    background-color: %(hover)s;
    border-color: %(border)s;
}
QToolButton:pressed,
QToolButton:checked {
    background-color: %(selection)s;
    border-color: %(accent)s;
}
/* 工具组选中态要有「明显高亮背景」（Prompt §4.3）*/
QToolButton:checked {
    background-color: %(selection)s;
}
QToolButton:disabled {
    color: %(disabled)s;
}

/* ---- 列表 / 表格 ---- */
QListView, QListWidget, QTreeView, QTableView {
    background-color: %(panel)s;
    alternate-background-color: %(window)s;
    border: 1px solid %(border)s;
    selection-background-color: %(selection)s;
    outline: none;
}
QListView::item:selected, QListWidget::item:selected {
    background-color: %(selection)s;
    color: %(text)s;
}

/* ---- 输入控件 ---- */
QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox, QPlainTextEdit, QTextEdit {
    background-color: %(window)s;
    border: 1px solid %(border)s;
    border-radius: 3px;
    padding: 3px 6px;
    selection-background-color: %(selection)s;
}
QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus {
    border-color: %(accent)s;
}
QLineEdit:disabled, QComboBox:disabled {
    color: %(disabled)s;
    background-color: %(panel)s;
}
QComboBox::drop-down {
    border: none;
    width: 18px;
}
QComboBox QAbstractItemView {
    background-color: %(panel)s;
    border: 1px solid %(border)s;
    selection-background-color: %(selection)s;
}

/* ---- 按钮 ---- */
QPushButton {
    background-color: %(panel)s;
    border: 1px solid %(border)s;
    border-radius: 3px;
    padding: 5px 16px;
}
QPushButton:hover {
    border-color: %(accent)s;
}
QPushButton#primaryButton {
    background-color: %(accent)s;
    border: 1px solid %(accent)s;
    color: %(accentText)s;
}
QPushButton#primaryButton:hover {
    background-color: %(accentHover)s;
    border-color: %(accentHover)s;
}

/* ---- 页签 ---- */
QTabWidget::pane {
    border: 1px solid %(border)s;
    top: -1px;
}
QTabBar::tab {
    background-color: %(window)s;
    border: 1px solid %(border)s;
    border-bottom: none;
    padding: 6px 14px;
    margin-right: 1px;
}
QTabBar::tab:selected {
    background-color: %(panel)s;
    border-top: 2px solid %(accent)s;
    color: %(accentText)s;
}

/* ---- 状态栏 / 菜单 / 滚动条 ---- */
QStatusBar {
    background-color: %(panel)s;
    border-top: 1px solid %(border)s;
}
QStatusBar::item { border: none; }
QMenuBar { background-color: %(panel)s; }
QMenuBar::item:selected { background-color: %(selection)s; }
QMenu {
    background-color: %(panel)s;
    border: 1px solid %(border)s;
}
QMenu::item:selected { background-color: %(selection)s; }
QMenu::separator { height: 1px; background: %(border)s; margin: 4px 8px; }

QScrollBar:vertical {
    background: %(window)s;
    width: 10px;
    margin: 0;
}
QScrollBar::handle:vertical {
    background: %(border)s;
    border-radius: 5px;
    min-height: 24px;
}
QScrollBar::handle:vertical:hover { background: %(accent)s; }
QScrollBar:horizontal {
    background: %(window)s;
    height: 10px;
    margin: 0;
}
QScrollBar::handle:horizontal {
    background: %(border)s;
    border-radius: 5px;
    min-width: 24px;
}
QScrollBar::handle:horizontal:hover { background: %(accent)s; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }

QSplitter::handle { background-color: %(border)s; }
QSplitter::handle:horizontal { width: 1px; }
QSplitter::handle:vertical { height: 1px; }
)");

    // hover 用一个介于 panel 与 selection 之间的值：从既有常量派生，
    // 不另写一个字面量颜色（Prompt §七要求颜色集中在 Theme）。
    const QString hover = QColor(Dark::kPanel).lighter(118).name();

    return fillStyleSheet(sheet, {
        {QStringLiteral("window"), QString::fromLatin1(Dark::kWindow)},
        {QStringLiteral("panel"), QString::fromLatin1(Dark::kPanel)},
        {QStringLiteral("text"), QString::fromLatin1(Dark::kText)},
        {QStringLiteral("border"), QString::fromLatin1(Dark::kBorder)},
        {QStringLiteral("accent"), QString::fromLatin1(Dark::kAccent)},
        {QStringLiteral("accentHover"), QString::fromLatin1(Dark::kAccentHover)},
        {QStringLiteral("accentText"), QString::fromLatin1(Dark::kAccentText)},
        {QStringLiteral("selection"), QString::fromLatin1(Dark::kSelection)},
        {QStringLiteral("disabled"), QString::fromLatin1(Dark::kDisabled)},
        {QStringLiteral("hover"), hover},
    });
}

QString Theme::lightStyleSheet() {
    const QString sheet = QStringLiteral(R"(
QWidget {
    background-color: %(window)s;
    color: %(text)s;
}
QToolBar {
    background-color: %(panel)s;
    border: none;
    border-bottom: 1px solid %(border)s;
    spacing: 2px;
    padding: 2px 4px;
}
QToolBar::separator {
    background-color: %(border)s;
    width: 1px;
    margin: 4px 4px;
}
QToolButton {
    background-color: transparent;
    border: 1px solid transparent;
    border-radius: 3px;
    padding: 2px;
}
QToolButton:hover { border-color: %(border)s; background-color: %(window)s; }
QToolButton:checked { background-color: %(selection)s; }
QGroupBox {
    border: 1px solid %(border)s;
    border-radius: 3px;
    margin-top: 10px;
    padding-top: 6px;
}
QGroupBox::title {
    subcontrol-origin: margin;
    subcontrol-position: top left;
    left: 8px;
    padding: 0 4px;
    color: %(accent)s;
}
QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox, QPlainTextEdit {
    background-color: %(panel)s;
    border: 1px solid %(border)s;
    border-radius: 3px;
    padding: 3px 6px;
}
QLineEdit:focus, QComboBox:focus { border-color: %(accent)s; }
QPushButton#primaryButton {
    background-color: %(accent)s;
    border: 1px solid %(accent)s;
    color: %(accentText)s;
}
QPushButton#primaryButton:hover { background-color: %(accentHover)s; }
QTabBar::tab {
    background-color: %(window)s;
    border: 1px solid %(border)s;
    border-bottom: none;
    padding: 6px 14px;
    margin-right: 1px;
}
QTabBar::tab:selected {
    background-color: %(panel)s;
    border-top: 2px solid %(accent)s;
}
QStatusBar {
    background-color: %(panel)s;
    border-top: 1px solid %(border)s;
}
QListView, QListWidget {
    background-color: %(panel)s;
    border: 1px solid %(border)s;
    selection-background-color: %(selection)s;
}
QScrollBar:vertical { background: %(window)s; width: 10px; }
QScrollBar::handle:vertical { background: %(border)s; border-radius: 5px; min-height: 24px; }
QScrollBar:horizontal { background: %(window)s; height: 10px; }
QScrollBar::handle:horizontal { background: %(border)s; border-radius: 5px; min-width: 24px; }
QSplitter::handle { background-color: %(border)s; }
)");

    return fillStyleSheet(sheet, {
        {QStringLiteral("window"), QString::fromLatin1(Light::kWindow)},
        {QStringLiteral("panel"), QString::fromLatin1(Light::kPanel)},
        {QStringLiteral("text"), QString::fromLatin1(Light::kText)},
        {QStringLiteral("border"), QString::fromLatin1(Light::kBorder)},
        {QStringLiteral("accent"), QString::fromLatin1(Light::kAccent)},
        {QStringLiteral("accentHover"), QString::fromLatin1(Light::kAccentHover)},
        {QStringLiteral("accentText"), QString::fromLatin1(Light::kAccentText)},
        {QStringLiteral("selection"), QString::fromLatin1(Light::kSelection)},
    });
}

void Theme::applyDark(QApplication& app) {
    app.setPalette(darkPalette());
    app.setStyleSheet(darkStyleSheet());
}

void Theme::applyLight(QApplication& app) {
    app.setPalette(lightPalette());
    app.setStyleSheet(lightStyleSheet());
}

void Theme::installDark(QApplication& app) { applyDark(app); }

void Theme::installLight(QApplication& app) { applyLight(app); }

}  // namespace weld::dr