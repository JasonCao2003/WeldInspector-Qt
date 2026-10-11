// 工具栏图标：**程序化绘制**，不引外部图片资源。
//
// ⚠️ 为什么不放 .svg / .png：
//   1. 本项目此前 47 个动作全部依赖 `QStyle::standardIcon()`，那是**通用的
//      系统图标**（「上一页箭头」被拿来当「水平镜像」用）。图标与功能对不上，
//      评审员只能靠 hover 提示才知道哪个按钮是干什么的 —— 图标就白放了。
//   2. 引外部资源要连带一套 .qrc + 安装路径 + 高 DPI 多倍图 + 主题双色，
//      而这个工具栏只有 13 个图标。用 QPainter 画出来的好处是：**跟着当前
//      调色板自动换色**（深色主题 / 浅色主题各画一遍），也不会因为资源没
//      打包进去而变成空白按钮。
//   3. 绘制用的坐标固定在 24×24 的逻辑网格上，任何输出尺寸都按比例缩放，
//      所以 16 / 24 / 32 三个尺寸是同一份几何，不会走形。
//
// 图标语义（与 ToolBarBuilder 一一对应）：
//   kFit              外框 + 内框（缩放到框内）
//   kReset            整圈回旋箭头
//   kContrastUp/Down  半黑圆 + ＋/−
//   kInvert           对角分色的方块（负片）
//   kMirrorHorizontal 竖虚线轴 + 左右相向三角
//   kRotateCcw/Cw     圆弧箭头（逆 / 顺时针）
//   kTags             吊牌（图元/标签）
//   kExportImage      向下箭头 + 托盘（导出）
//   kPan              四向十字箭头
//   kDrawBox          虚线框 + 起手十字
//   kRuler            刻度尺
//   kCalibrate        尺寸线（两端箭头 + 端线，量取一段已知长度）
#pragma once

#include <QColor>
#include <QIcon>

namespace weld::dr {

/// 工具栏图标工厂。
class IconFactory {
public:
    /// 图标种类。名字描述**形状**而不是动作 —— 同一个形状可以服务多个
    /// 动作（例如 kContrastUp 只给「增加对比度」用）。
    enum class Glyph {
        kFit,               ///< 自适应大小
        kReset,             ///< 恢复原图
        kContrastUp,        ///< 增加对比度
        kContrastDown,      ///< 降低对比度
        kInvert,            ///< 正负片
        kMirrorHorizontal,  ///< 左右翻转
        kRotateCcw,         ///< 逆时针旋转
        kRotateCw,          ///< 顺时针旋转
        kTags,              ///< DICOM 图元数据
        kExportImage,       ///< 另存为图片
        kPan,               ///< 拖动画布
        kDrawBox,           ///< 框选区域
        kRuler,             ///< 直尺
        kCalibrate,         ///< 间距标定
    };

    /// 生成图标。
    ///
    /// @param color 线条颜色。**由调用方从当前 QPalette 取**，不要写死 ——
    ///        写死的话切到浅色主题时图标会与背景同色，整个工具栏变成一排空白。
    /// @return 含 Normal / Disabled 两种状态、16 / 24 / 32 三个尺寸的图标。
    ///         永不返回空 QIcon。
    static QIcon make(Glyph glyph, const QColor& color);

    /// 在 24×24 逻辑网格上绘制单个字形（供测试与复用）。
    ///
    /// @param size 输出像素边长；内部按 size / 24 缩放。
    static QPixmap render(Glyph glyph, int size, const QColor& color);
};

}  // namespace weld::dr