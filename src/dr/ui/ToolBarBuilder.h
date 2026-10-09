// 单行工具栏装配。
//
// 13 项，一行放下：看图 2 + 调图 6 + 画布操作 3 + 导出与元数据 2。
//
// ⚠️ 曾经是**两行 47 项**。裁剪到 13 项后合并成一行 —— 两行的价值只在于
//    「不把 47 个按钮挤到换行」，13 个 24px 图标加 3 个分组间隔约 400px，
//    一行完全放得下。留两行会让画布白白少掉一行高度。
//
// 图标一律来自 IconFactory（程序化绘制），**不用 QStyle::standardIcon**。
// 后者是通用系统图标，此前出现过「用『上一页箭头』当水平镜像」「用
//『重置对话框』当自适应大小」这种图标与功能对不上的情况 —— 评审员只能
// 靠 hover 提示才知道按钮干什么，图标就白放了。
#pragma once

#include <QIcon>
#include <QKeySequence>
#include <QString>

class QAction;
class QActionGroup;
class QToolBar;
class QWidget;

namespace weld::dr {

/// 工具栏定义。
class ToolBarBuilder {
public:
    /// 视图 / 显示 / 导出类（10 项）。
    struct ViewActions {
        QAction* fitInView = nullptr;         ///< 1. 自适应大小
        QAction* reset = nullptr;             ///< 2. 恢复原图
        QAction* increaseContrast = nullptr;  ///< 3. 增加对比度
        QAction* decreaseContrast = nullptr;  ///< 4. 降低对比度
        QAction* invert = nullptr;            ///< 5. 正负片
        QAction* mirrorHorizontal = nullptr;  ///< 6. 左右翻转
        QAction* rotateCcw = nullptr;         ///< 7. 逆时针旋转 90°
        QAction* rotateCw = nullptr;          ///< 8. 顺时针旋转 90°
        QAction* dicomTagInfo = nullptr;      ///< 9. DICOM 图元数据
        QAction* saveAs = nullptr;            ///< 10. 另存为图片 + JSON

        int count() const { return 10; }
    };

    /// 画布操作类（3 项）。
    ///
    /// ⚠️ 直尺是**开关**，不是模式。它回答的是「要不要在画布边缘显示 mm
    ///    刻度」，与「鼠标按下后干什么」无关。见 Actions::toolGroup。
    struct ToolActions {
        QAction* pan = nullptr;        ///< 1. 拖动画布
        QAction* reviewBox = nullptr;  ///< 2. 框选区域（拖框补录漏检）
        QAction* ruler = nullptr;      ///< 3. 直尺（开关）

        int count() const { return 3; }
    };

    /// 装配后的所有动作。
    struct Actions {
        ViewActions view;
        ToolActions tool;

        /// 画布模式的互斥组（只有「拖动画布」「框选区域」）。
        QActionGroup* toolGroup = nullptr;

        int count() const { return view.count() + tool.count(); }
    };

    /// 装配工具栏。
    ///
    /// @param owner  动作的 parent（一般是 MainWindow）。
    /// @param parent 工具栏的 parent。
    /// @param out    装配出的动作（出参）。
    /// @return **一个** QToolBar（非拥有指针，生命周期挂在 parent 上）。
    static QList<QToolBar*> build(QWidget* owner, QWidget* parent, Actions* out);

    /// 图标资源缺失时的兜底图标。
    ///
    /// @deprecated IconFactory 自己画图标，正常路径不会再走到这里。
    ///             保留是因为 MainWindow 的历史调用点还在，且它给出的
    ///             「绝不返回空图标」约定仍是对的。
    static QIcon fallbackIcon(QIcon preferred, const QString& name);

private:
    /// @param id 稳定标识，写进 QAction::objectName()。
    ///
    /// ⚠️ 必须是**不变的 ASCII**，不能用 text —— text 会随翻译变化，
    ///    而用户的快捷键设置是按 id 存进 QSettings 的。用 text 当键的话，
    ///    切一次语言，用户改过的所有快捷键都会失效。
    static QAction* addAction(QToolBar* bar, const QString& id, const QString& text,
                              const QString& tip, const QIcon& icon,
                              const QKeySequence& shortcut);
};

}  // namespace weld::dr