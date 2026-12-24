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

constexpr int kIconSize = 24;

constexpr const char* kGlyphProperty = "weldGlyph";

// 从调色板取图标颜色
QColor iconColor(const QWidget* parent) {
    if (parent != nullptr) {
        const QColor color = parent->palette().color(QPalette::ButtonText);
        if (color.isValid()) return color;
    }
    return QColor(Theme::Dark::kText);
}

// 设置一个动作的 tooltip / statusTip / shortcut
void configure(QAction* action, const QString& tip, const QIcon& icon,
               const QKeySequence& shortcut) {
    action->setToolTip(tip);
    action->setStatusTip(tip);
    action->setIcon(icon);
    action->setIconVisibleInMenu(true);
    if (!shortcut.isEmpty()) {
        action->setShortcut(shortcut);
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    }
}

// 图标告警只打一次 —— 缺资源时每个动作都刷一行同样的日志没有信息量
bool warnIconOnce(const QString& name) {
    static QSet<QString> warned;
    if (warned.contains(name)) return false;
    warned.insert(name);
    weld::Logger::instance().app(
        QStringLiteral("WARNING"), QString::fromLatin1(kLogger),
        QStringLiteral("图标缺失，已用系统图标兜底：%1").arg(name));
    return true;
}

}

QIcon ToolBarBuilder::fallbackIcon(QIcon preferred, const QString& name) {
    if (!preferred.isNull()) return preferred;
    if (warnIconOnce(name)) {
    }
    return QIcon();
}

QAction* ToolBarBuilder::addAction(QToolBar* bar, const QString& id, const QString& text,
                                    const QString& tip, IconFactory::Glyph glyph,
                                    const QKeySequence& shortcut) {
    QIcon effective = IconFactory::make(glyph, iconColor(bar));
    if (effective.isNull() && bar != nullptr) {
        effective = bar->style()->standardIcon(QStyle::SP_FileDialogDetailedView);
        fallbackIcon(QIcon(), text);
    }
    auto* action = new QAction(effective, text, bar);
    if (!id.isEmpty()) action->setObjectName(id);
    action->setProperty(kGlyphProperty, int(glyph));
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

    auto* bar = new QToolBar(QStringLiteral("工具"), parent);
    bar->setObjectName(QStringLiteral("drToolBar"));
    bar->setIconSize(QSize(kIconSize, kIconSize));
    bar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    Q_UNUSED(owner)

    view.fitInView =
        addAction(bar, QStringLiteral("FitInView"), QStringLiteral("自适应大小"), QStringLiteral("按窗口大小自适应图像（保持宽高比）"),
                  IconFactory::Glyph::kFit, QKeySequence(QStringLiteral("Ctrl+0")));
    view.reset = addAction(bar, QStringLiteral("ResetView"), QStringLiteral("恢复原图"),
                           QStringLiteral("恢复初始缩放、平移、旋转、镜像与窗宽窗位"
                              "（不动已保存的标注）"),
                           IconFactory::Glyph::kReset,
                           QKeySequence(QStringLiteral("Ctrl+R")));
    bar->addSeparator();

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
    tool.reviewBox->setChecked(true);

    tool.ruler = addAction(bar, QStringLiteral("ToolRuler"), QStringLiteral("直尺"),
                           QStringLiteral("在图上点击两点测量距离（已标定显示 mm，否则 px）；"
                              "右键清空，测距线不保存"),
                           IconFactory::Glyph::kRuler,
                           QKeySequence(QStringLiteral("Ctrl+M")));
    tool.ruler->setCheckable(true);
    out->toolGroup->addAction(tool.ruler);
    bar->addSeparator();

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

}