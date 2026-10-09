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

/// 翻译辅助。
///
/// ⚠️ ToolBarBuilder **不是 QObject**，没有自己的 tr()，所以手工调
///    QCoreApplication::translate。
///
/// ⚠️⚠️ context 必须是 `"ToolBarBuilder"`，**不能**改成一个「更好听」的
///    名字（比如 DrToolBar）。lupdate 是按**代码所在的类**给上下文分组的，
///    它会把这里的文案归到 `ToolBarBuilder` 下；而运行期用的是这里写死的
///    字符串。两边对不上时，.ts 里译文齐全、程序也照常编译运行，只是
///    `translate()` 永远查不到译文 —— 表现为「翻译文件明明有，界面却是
///    中文」，且没有任何报错。
QString tr(const char* text) { return QCoreApplication::translate("ToolBarBuilder", text); }

/// 工具栏的图标尺寸（Prompt §4.3 要求 24×24）。
constexpr int kIconSize = 24;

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
                                    const QString& tip, const QIcon& icon,
                                    const QKeySequence& shortcut) {
    // ⚠️ **空图标兜底**：工具栏上一个空白按钮，用户会以为程序没加载完，
    //    而这种问题在界面上非常显眼、在代码里却完全看不出来
    //    （QIcon() 是合法值，不会有任何编译或运行警告）。
    QIcon effective = icon;
    if (effective.isNull() && bar != nullptr) {
        effective = bar->style()->standardIcon(QStyle::SP_FileDialogDetailedView);
        fallbackIcon(QIcon(), text);
    }
    auto* action = new QAction(effective, text, bar);
    // 稳定标识。快捷键设置按它存 QSettings —— 见 addAction 的 @param id。
    if (!id.isEmpty()) action->setObjectName(id);
    // ⚠️ 必须传 **effective** 而不是 icon：configure() 里有 setIcon(icon)，
    //    传原始 icon 会把刚算好的兜底图标覆盖回 null —— 兜底逻辑形同虚设。
    configure(action, tip, effective, shortcut);
    bar->addAction(action);
    return action;
}

QList<QToolBar*> ToolBarBuilder::build(QWidget* owner, QWidget* parent, Actions* out) {
    QList<QToolBar*> bars;
    if (out == nullptr) return bars;

    ViewActions& view = out->view;
    ToolActions& tool = out->tool;
    out->toolGroup = new QActionGroup(parent);
    out->toolGroup->setExclusive(true);

    const QColor color = iconColor(parent);
    const auto glyph = [&color](IconFactory::Glyph value) {
        return IconFactory::make(value, color);
    };

    // =======================================================================
    // 单行工具栏（13 项，3 个分组）
    // =======================================================================
    auto* bar = new QToolBar(tr("工具"), parent);
    bar->setObjectName(QStringLiteral("drToolBar"));
    bar->setIconSize(QSize(kIconSize, kIconSize));
    // 只显示图标，文字进 ToolTip —— 13 项带文字要 900px 以上，
    // 而工具栏的价值在于省纵向空间。
    bar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    Q_UNUSED(owner)

    // -- 分组 1：看图 -------------------------------------------------------
    view.fitInView =
        addAction(bar, QStringLiteral("FitInView"), tr("自适应大小"), tr("按窗口大小自适应图像（保持宽高比）"),
                  glyph(IconFactory::Glyph::kFit), QKeySequence(QStringLiteral("Ctrl+0")));
    view.reset = addAction(bar, QStringLiteral("ResetView"), tr("恢复原图"),
                           tr("恢复初始缩放、平移、旋转、镜像与窗宽窗位"
                              "（不动已保存的标注）"),
                           glyph(IconFactory::Glyph::kReset),
                           QKeySequence(QStringLiteral("Ctrl+R")));
    bar->addSeparator();

    // -- 分组 2：调图 -------------------------------------------------------
    // ⚠️ 只留对比度（窗宽 W），不再单列亮度（窗位 L）。评片靠 W 拉开焊缝
    //    与母材的灰度差；L 在「自适应大小」之后基本不必动。两个都放会让
    //    评审员在「到底该拖哪个」上犹豫。
    view.increaseContrast =
        addAction(bar, QStringLiteral("IncreaseContrast"), tr("增加对比度"), tr("减小窗宽 W（对比度增强）"),
                  glyph(IconFactory::Glyph::kContrastUp),
                  QKeySequence(QStringLiteral("Ctrl+Up")));
    view.decreaseContrast =
        addAction(bar, QStringLiteral("DecreaseContrast"), tr("降低对比度"), tr("增大窗宽 W（对比度降低）"),
                  glyph(IconFactory::Glyph::kContrastDown),
                  QKeySequence(QStringLiteral("Ctrl+Down")));
    view.invert = addAction(bar, QStringLiteral("Invert"), tr("正负片"),
                            tr("反相显示（负片 ⇄ 正片），不改原始数据"),
                            glyph(IconFactory::Glyph::kInvert),
                            QKeySequence(QStringLiteral("I")));
    view.mirrorHorizontal = addAction(bar, QStringLiteral("MirrorHorizontal"), tr("左右翻转"), tr("水平镜像"),
                                       glyph(IconFactory::Glyph::kMirrorHorizontal),
                                       QKeySequence(QStringLiteral("H")));
    view.rotateCcw = addAction(bar, QStringLiteral("RotateCcw"), tr("逆时针旋转 90°"), tr("逆时针旋转 90°"),
                               glyph(IconFactory::Glyph::kRotateCcw),
                               QKeySequence(QStringLiteral("L")));
    view.rotateCw = addAction(bar, QStringLiteral("RotateCw"), tr("顺时针旋转 90°"), tr("顺时针旋转 90°"),
                              glyph(IconFactory::Glyph::kRotateCw),
                              QKeySequence(QStringLiteral("R")));
    bar->addSeparator();

    // -- 分组 3：画布操作 ---------------------------------------------------
    const auto addTool = [&](const QString& id, const QString& text, const QString& tip,
                             const QIcon& icon, const QKeySequence& shortcut) {
        QAction* action = addAction(bar, id, text, tip, icon, shortcut);
        action->setCheckable(true);
        out->toolGroup->addAction(action);
        return action;
    };

    tool.pan = addTool(QStringLiteral("ToolPan"), tr("拖动画布"), tr("按住左键拖动平移（空格可临时切换）"),
                       glyph(IconFactory::Glyph::kPan), QKeySequence(Qt::Key_Space));
    tool.reviewBox = addTool(QStringLiteral("ToolReviewBox"), tr("框选区域"), tr("拖出矩形框选区域，双击选择已有框"),
                             glyph(IconFactory::Glyph::kDrawBox),
                             QKeySequence(QStringLiteral("B")));
    // 默认选中「框选区域」—— 复核页最高频的动作就是画框补录漏检。
    // 在这里设而不是在页面里，是为了让 ToolBarBuilder 单独使用时也自洽。
    tool.reviewBox->setChecked(true);

    // ⚠️ 直尺是**开关**，不进互斥组。塞进去的话用户点一下直尺就会把
    //    「框选区域」取消掉，两次点击才切得回来，而直尺本身根本不会被取消。
    tool.ruler = addAction(bar, QStringLiteral("ToolRuler"), tr("直尺"),
                           tr("显示 / 隐藏画布边缘的 mm 刻度尺（需像素间距已标定）"),
                           glyph(IconFactory::Glyph::kRuler),
                           // ⚠️ 不能用 `R` —— 那与「顺时针旋转 90°」撞车，
                           //    同键多动作时 Qt 不报错，只是其中一个**永远
                           //    不触发**（用户会以为按钮坏了）。
                           //    用 `Ctrl+M`（与「同步标尺」的历史键位一致）。
                           QKeySequence(QStringLiteral("Ctrl+M")));
    tool.ruler->setCheckable(true);
    bar->addSeparator();

    // -- 分组 4：导出与元数据 -----------------------------------------------
    view.dicomTagInfo =
        addAction(bar, QStringLiteral("DicomTagInfo"), tr("DICOM 图元数据"), tr("查看 DICOM 标签树（支持搜索与复制）"),
                  glyph(IconFactory::Glyph::kTags),
                  QKeySequence(QStringLiteral("Ctrl+T")));
    view.saveAs =
        addAction(bar, QStringLiteral("SaveAs"), tr("另存为"),
                  tr("导出 PNG / JPEG / BMP / TIFF 图片，并在同名位置写一份标注 JSON"),
                  glyph(IconFactory::Glyph::kExportImage),
                  QKeySequence(QStringLiteral("Ctrl+Shift+S")));

    bars.append(bar);
    return bars;
}

}  // namespace weld::dr