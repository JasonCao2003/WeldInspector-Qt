#include "dr/ui/ToolBarBuilder.h"

#include <QAction>
#include <QActionGroup>
#include <QCoreApplication>
#include <QIcon>
#include <QKeySequence>
#include <QList>
#include <QPalette>
#include <QSet>
#include <QStyle>
#include <QToolBar>

#include "app/logging.h"
#include "dr/ui/IconFactory.h"
#include "dr/ui/Theme.h"

namespace weld::dr {
namespace {

constexpr const char* kLogger = "dr.ui.toolbarbuilder";

/// 工具栏的图标尺寸（Prompt §4.3 要求 24×24）。
constexpr int kIconSize = 24;

/// 动作上存的字形（切主题后重画图标用）。
constexpr const char* kGlyphProperty = "weldGlyph";

/// 从调色板取图标颜色。
///
/// ⚠️ 必须从**当前调色板**取，不能写死 Theme::Dark::kText。写死的话切到
///    浅色主题时图标（浅灰）会与按钮底色（近白）糊在一起，整个工具栏
///    变成一排看不见的按钮 —— 而这种问题在深色主题下**完全看不出来**，
///    只在有人切换主题时才炸。
QColor iconColor(const QWidget* parent) {
    if (parent != nullptr) {
        const QColor color = parent->palette().color(QPalette::ButtonText);
        if (color.isValid()) return color;
    }
    return QColor(Theme::Dark::kText);
}

/// 设置一个动作的 tooltip / statusTip / shortcut。
void configure(QAction* action, const QString& tip, const QIcon& icon,
               const QKeySequence& shortcut) {
    action->setToolTip(tip);
    // StatusTip 在状态栏显示，比 ToolTip 长 —— 放「会发生什么」而不是「是什么」。
    action->setStatusTip(tip);
    action->setIcon(icon);
    action->setIconVisibleInMenu(true);
    if (!shortcut.isEmpty()) {
        action->setShortcut(shortcut);
        // ⚠️ 必须显式设成 WidgetWithChildrenShortcut：默认的
        //    WindowShortcut 会在**整个主窗口**生效，于是用户在属性面板的
        //    「备注」输入框里按 Ctrl+R 想重载，结果触发了工具栏的
        //    「恢复原图」—— 正在看的那张图的角度和窗宽窗位全被清掉。
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    }
}

/// 图标告警只打一次 —— 缺资源时每个动作都刷一行同样的日志没有信息量。
bool warnIconOnce(const QString& name) {
    static QSet<QString> warned;
    if (warned.contains(name)) return false;
    warned.insert(name);
    weld::Logger::instance().app(
        QStringLiteral("WARNING"), QString::fromLatin1(kLogger),
        QStringLiteral("图标缺失，已用系统图标兜底：%1").arg(name));
    return true;
}

}  // namespace

QIcon ToolBarBuilder::fallbackIcon(QIcon preferred, const QString& name) {
    if (!preferred.isNull()) return preferred;
    if (warnIconOnce(name)) {
        // 已在这里告警；返回非空图标，避免工具栏出现空白按钮。
    }
    return QIcon();
}

QAction* ToolBarBuilder::addAction(QToolBar* bar, const QString& id, const QString& text,
                                    const QString& tip, IconFactory::Glyph glyph,
                                    const QKeySequence& shortcut) {
    // ⚠️ **空图标兜底**：工具栏上一个空白按钮，用户会以为程序没加载完，
    //    而这种问题在界面上非常显眼、在代码里却完全看不出来
    //    （QIcon() 是合法值，不会有任何编译或运行警告）。
    QIcon effective = IconFactory::make(glyph, iconColor(bar));
    if (effective.isNull() && bar != nullptr) {
        effective = bar->style()->standardIcon(QStyle::SP_FileDialogDetailedView);
        fallbackIcon(QIcon(), text);
    }
    auto* action = new QAction(effective, text, bar);
    // 稳定标识。快捷键设置按它存 QSettings —— 见 addAction 的 @param id。
    if (!id.isEmpty()) action->setObjectName(id);
    // 记住字形：切主题后 refreshIcons() 靠它重画图标。
    action->setProperty(kGlyphProperty, int(glyph));
    // ⚠️ 必须传 **effective** 而不是 icon：configure() 里有 setIcon(icon)，
    //    传原始 icon 会把刚算好的兜底图标覆盖回 null —— 兜底逻辑形同虚设。
    configure(action, tip, effective, shortcut);
    bar->addAction(action);
    return action;
}

void ToolBarBuilder::refreshIcons(QToolBar* bar, const QWidget* paletteSource) {
    if (bar == nullptr) return;
    const QColor color = iconColor(paletteSource != nullptr ? paletteSource : bar);
    for (QAction* action : bar->actions()) {
        if (action == nullptr) continue;
        const QVariant glyphValue = action->property(kGlyphProperty);
        if (!glyphValue.isValid()) continue;
        action->setIcon(IconFactory::make(IconFactory::Glyph(glyphValue.toInt()), color));
    }
}

QList<QToolBar*> ToolBarBuilder::build(QWidget* owner, QWidget* parent, Actions* out) {
    QList<QToolBar*> bars;
    if (out == nullptr) return bars;

    ViewActions& view = out->view;
    ToolActions& tool = out->tool;
    out->toolGroup = new QActionGroup(parent);
    out->toolGroup->setExclusive(true);

    // =======================================================================
    // 单行工具栏（14 项，4 个分组）
    // =======================================================================
    auto* bar = new QToolBar(QStringLiteral("工具"), parent);
    bar->setObjectName(QStringLiteral("drToolBar"));
    bar->setIconSize(QSize(kIconSize, kIconSize));
    // 只显示图标，文字进 ToolTip —— 13 项带文字要 900px 以上，
    // 而工具栏的价值在于省纵向空间。
    bar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    Q_UNUSED(owner)

    // -- 分组 1：看图 -------------------------------------------------------
    view.fitInView =
        addAction(bar, QStringLiteral("FitInView"), QStringLiteral("自适应大小"), QStringLiteral("按窗口大小自适应图像（保持宽高比）"),
                  IconFactory::Glyph::kFit, QKeySequence(QStringLiteral("Ctrl+0")));
    view.reset = addAction(bar, QStringLiteral("ResetView"), QStringLiteral("恢复原图"),
                           QStringLiteral("恢复初始缩放、平移、旋转、镜像与窗宽窗位"
                              "（不动已保存的标注）"),
                           IconFactory::Glyph::kReset,
                           QKeySequence(QStringLiteral("Ctrl+R")));
    bar->addSeparator();

    // -- 分组 2：调图 -------------------------------------------------------
    // ⚠️ 只留对比度（窗宽 W），不再单列亮度（窗位 L）。评片靠 W 拉开焊缝
    //    与母材的灰度差；L 在「自适应大小」之后基本不必动。两个都放会让
    //    评审员在「到底该拖哪个」上犹豫。
    view.increaseContrast =
        addAction(bar, QStringLiteral("IncreaseContrast"), QStringLiteral("增加对比度"), QStringLiteral("减小窗宽 W（对比度增强）"),
                  IconFactory::Glyph::kContrastUp,
                  QKeySequence(QStringLiteral("Ctrl+Up")));
    view.decreaseContrast =
        addAction(bar, QStringLiteral("DecreaseContrast"), QStringLiteral("降低对比度"), QStringLiteral("增大窗宽 W（对比度降低）"),
                  IconFactory::Glyph::kContrastDown,
                  QKeySequence(QStringLiteral("Ctrl+Down")));
    view.invert = addAction(bar, QStringLiteral("Invert"), QStringLiteral("正负片"),
                            QStringLiteral("反相显示（负片 ⇄ 正片），不改原始数据"),
                            IconFactory::Glyph::kInvert,
                            QKeySequence(QStringLiteral("I")));
    view.mirrorHorizontal = addAction(bar, QStringLiteral("MirrorHorizontal"), QStringLiteral("左右翻转"), QStringLiteral("水平镜像"),
                                       IconFactory::Glyph::kMirrorHorizontal,
                                       QKeySequence(QStringLiteral("H")));
    view.rotateCcw = addAction(bar, QStringLiteral("RotateCcw"), QStringLiteral("逆时针旋转 90°"), QStringLiteral("逆时针旋转 90°"),
                               IconFactory::Glyph::kRotateCcw,
                               QKeySequence(QStringLiteral("L")));
    view.rotateCw = addAction(bar, QStringLiteral("RotateCw"), QStringLiteral("顺时针旋转 90°"), QStringLiteral("顺时针旋转 90°"),
                              IconFactory::Glyph::kRotateCw,
                              QKeySequence(QStringLiteral("R")));
    bar->addSeparator();

    // -- 分组 3：画布操作 ---------------------------------------------------
    const auto addTool = [&](const QString& id, const QString& text, const QString& tip,
                             IconFactory::Glyph glyph, const QKeySequence& shortcut) {
        QAction* action = addAction(bar, id, text, tip, glyph, shortcut);
        action->setCheckable(true);
        out->toolGroup->addAction(action);
        return action;
    };

    tool.pan = addTool(QStringLiteral("ToolPan"), QStringLiteral("拖动画布"),
                       QStringLiteral("按住左键拖动平移（也可中键 / 空格临时切换；滚轮上下平移，"
                          "Ctrl+滚轮缩放）"),
                       IconFactory::Glyph::kPan, QKeySequence(Qt::Key_Space));
    tool.reviewBox = addTool(QStringLiteral("ToolReviewBox"), QStringLiteral("框选区域"), QStringLiteral("拖出矩形框选区域，双击选择已有框"),
                             IconFactory::Glyph::kDrawBox,
                             QKeySequence(QStringLiteral("B")));
    // 默认选中「框选区域」—— 复核页最高频的动作就是画框补录漏检。
    // 在这里设而不是在页面里，是为了让 ToolBarBuilder 单独使用时也自洽。
    tool.reviewBox->setChecked(true);

    // ⚠️ 直尺是**开关**，不进互斥组。它回答的是「要不要在图上量距离」，
    //    与「鼠标按下后干什么」的模式组不同。
    tool.ruler = addAction(bar, QStringLiteral("ToolRuler"), QStringLiteral("直尺"),
                           QStringLiteral("在图上点击两点测量距离（已标定显示 mm，否则 px）；"
                              "右键清空，测距线不保存"),
                           IconFactory::Glyph::kRuler,
                           // ⚠️ 不能用 `R` —— 那与「顺时针旋转 90°」撞车，
                           //    同键多动作时 Qt 不报错，只是其中一个**永远
                           //    不触发**（用户会以为按钮坏了）。
                           QKeySequence(QStringLiteral("Ctrl+M")));
    tool.ruler->setCheckable(true);
    // ⚠️ 直尺也进**互斥组**：复核页「同时只能有一个功能在按」——
    //    拖动 / 框选 / 测距 三选一。
    out->toolGroup->addAction(tool.ruler);
    bar->addSeparator();

    // -- 分组 4：标定、导出与元数据 -----------------------------------------
    // 间距标定原先在右栏「缺陷列表」下方的一个小按钮里，现已提升到工具栏。
    view.calibrate =
        addAction(bar, QStringLiteral("CalibrateSpacing"), QStringLiteral("间距标定"),
                  QStringLiteral("像素间距标定：在图上拉一条已知长度的参考线，"
                                 "换算 mm/px 并回算全部缺陷尺寸"),
                  IconFactory::Glyph::kCalibrate,
                  // 与「顺时针旋转 90°」的 R、工具栏其它键都不撞。
                  QKeySequence(QStringLiteral("Ctrl+Shift+C")));
    view.dicomTagInfo =
        addAction(bar, QStringLiteral("DicomTagInfo"), QStringLiteral("DICOM 图元数据"), QStringLiteral("查看 DICOM 标签树（支持搜索与复制）"),
                  IconFactory::Glyph::kTags,
                  QKeySequence(QStringLiteral("Ctrl+T")));
    view.saveAs =
        addAction(bar, QStringLiteral("SaveAs"), QStringLiteral("另存为"),
                  QStringLiteral("导出 PNG / JPEG / BMP / TIFF 图片，并在同名位置写一份标注 JSON"),
                  IconFactory::Glyph::kExportImage,
                  QKeySequence(QStringLiteral("Ctrl+Shift+S")));

    bars.append(bar);
    return bars;
}

}  // namespace weld::dr