// 人工复核 —— 看着 AI 检出的缺陷，逐条确认、修正或补录。
//
// ## 布局：两栏
//
//   ┌─ 单行工具栏：14 项（看图 / 调图 / 画布操作 / 标定与导出）───────┐
//   ├────────────────────────────────────────────────┬──────────────┤
//   │   ImageCanvas（DR）                            │ 缺陷列表      │
//   │   16bit + W/L + 测距 + 缺陷叠加框               │ 质量等级      │
//   │                                                │  ~380px      │
//   │            自适应拉伸                            │              │
//   └────────────────────────────────────────────────┴──────────────┘
//
// ⚠️ 右栏原为四页签（缺陷复核 / 评片信息 / 图片工具 / 设置）。已收拢：
//    * 「评片信息」的标准并入「质量等级」，结论由评定结论下拉代表；
//    * 「图片工具」移除，W/L 与缩放读数移到状态栏；
//    * 「设置」里的语言移到左侧「设置」页，其余开关随页签移除；
//    * 逐条改缺陷（类别 / 等级 / 备注 / 删除 / 恢复）改为**点击图中的
//      缺陷时弹出对话框**（DefectEditDialog），右栏只剩列表 + 质量等级。
//
// ⚠️ 这里原本还有第三栏「复核影像」列表（~300px）。已删除：
//    人工复核**不是选片入口**，影像由上游页面带进来 ——
//      * 「智能评片」页的检测结果  → MainWindow::gotoReviewImage()
//      * 「历史任务」页的记录      → MainWindow::gotoReviewImage()
//    页内再放一份列表等于同一个动作有三个入口，而那一栏会一直占着
//    300px 把画布挤窄（4096px 的片子少看一圈）。
//
// ## 两种进入方式
//
//   1. 上游页面带 imageId 跳进来 → 直接载入那张影像；
//   2. 直接点左侧导航的「人工复核」→ **什么都不显示**，画布上给一行
//      「下一步该去哪」的提示（见 clearContext / onEntered）。
//
//    两种方式由 MainWindow::reviewImageRequested_ 区分（跳转也走
//    gotoPage，不区分的话跳进来会立刻被清空）。
//
// ## 铁律
//
// ⚠️ **所有缺陷改动都必须走 Repository**，只有它知道怎么往
//    defect_change_log 追加审计记录（该表有触发器只允许 INSERT）。
//    本页与 DefectPanel 都不直接发 SQL。
//
// ⚠️ 影像来源是已入库的检测结果。本页**没有**「导入图片」入口 ——
//    复核的对象必须是已检出的缺陷；看新片子走「智能评片」页。
#pragma once

#include <QList>
#include <QWidget>

#include "dr/core/ImageData.h"
#include "dr/core/PixelSpacing.h"
#include "core/review_document.h"
#include "dr/ui/ToolBarBuilder.h"

#include <memory>

#include <functional>

class QLabel;
class QToolBar;

namespace weld {

class Database;
class Repository;
class MainWindow;

class DefectPanel;
class ReviewImageLoader;

namespace dr {
class ImageCanvas;
class PropertyPanel;
struct DefectOverlay;
}  // namespace dr

/// 人工复核。
class ReviewPage : public QWidget {
    Q_OBJECT

public:
    explicit ReviewPage(MainWindow* owner, QWidget* parent = nullptr);
    ~ReviewPage() override;

    // -- 给 MainWindow / 其它页面用的公开接口 --------------------------------

    /// 载入指定影像（智能评片页、历史任务页跳转过来时调）。
    void loadImage(qint64 imageId);

    /// 页面被切进来时调。
    ///
    /// @param hasRequestedImage 本次进入是否**带着**指定影像
    ///        （来自「智能评片」或「历史任务」的跳转）。为 false 时
    ///        清空上下文 —— 人工复核不是选片入口，直接点导航进来就该是空的。
    void onEntered(bool hasRequestedImage);

    /// 「另存为」：导出 PNG / JPEG / BMP / TIFF + 同名 labelme JSON。
    /// 工具栏的「另存为」与面板的导出请求都走这里。
    void exportCurrent() { onExportAs(); }

    /// 当前正在复核的影像 id；0 = 什么都没有（直接点导航进来的状态）。
    qint64 currentImageId() const { return imageId_; }

    /// 当前是否有未确认的缺陷改动（暂存）。
    bool hasPendingChanges() const;

    /// 处理未确认改动：弹「确认修改 / 放弃修改 / 取消」。
    /// @return true = 可以继续（已确认或已放弃）；false = 用户取消。
    bool resolvePendingChanges(const QString& context);

    dr::ImageCanvas* canvas() const { return canvas_; }
    DefectPanel* defectPanel() const { return defectPanel_; }
    dr::PropertyPanel* propertyPanel() const { return propertyPanel_; }

    /// 全部动作（供测试与快捷键自定义遍历）。
    const dr::ToolBarBuilder::Actions& actions() const { return actions_; }

    /// 工具栏。public 是因为**测试要断言它确实在布局里且可见** ——
    /// 上一版工具栏「建了但没进布局」，对象存在所以编译与单测全绿，
    /// 界面上却什么也没有。
    QList<QToolBar*> toolBars() const { return {bar_}; }

    /// 切主题后重画工具栏图标（图标颜色是构建期烘进 QPixmap 的）。
    void refreshToolbarIcons();

    /// 应用滚轮缩放步长（设置页改动时）。实际由画布使用。
    void setZoomStepPercent(int percent);

signals:
    /// 状态栏一句话提示。
    void statusMessage(const QString& text);


private slots:
    // -- 视图类（第 1 行工具栏）--------------------------------------------
    //
    // ⚠️ 只有 6 个，与工具栏第一行的 8 项一一对应（另两项是「另存为」
    //    与「DICOM 图元数据」，见文件末尾）。工具栏裁剪到 11 项时这里
    //    一并删过 —— 留着「有声明无实现」的槽，moc 会生成引用，链接期
    //    才炸，而报错信息完全看不出是哪次裁剪留下的。
    void onFitInView();
    void onResetView();
    void onIncreaseContrast();
    void onDecreaseContrast();
    void onInvert();
    void onMirrorHorizontal();
    void onRotateCcw();
    void onRotateCw();

    // -- 交互 --------------------------------------------------------------
    void onCursorMoved(const QPointF& imagePos, int rawValue);
    void onCanvasOverlayClicked(const QPointF& imagePos, int index);
    void onCanvasOverlayDrawn(const QPointF& topLeft, const QPointF& bottomRight);
    void onCanvasOverlayMoved(int index, const QPointF& topLeft, const QPointF& bottomRight);
    void onCanvasOverlayResized(int index, const QPointF& topLeft, const QPointF& bottomRight);
    void onCanvasOverlayDoubleClicked(int index);
    void onCanvasOverlaysTransformed(int quarterTurns, bool flipH, bool flipV);

    /// 画布上右键：弹出复核操作的上下文菜单。
    void showOverlayContextMenu(int index, const QPoint& globalPos);

    // -- 数据 --------------------------------------------------------------
    void onPlaceholderReady(qint64 imageId, const QPixmap& pixmap);
    void onRawReady(qint64 imageId, const dr::ImageData& image,
                    const dr::PixelSpacing& spacing, const QVariantMap& tags,
                    int windowWidth, int windowLevel, const QString& failed);
    void onLoadFailed(qint64 imageId, const QString& reason);

    void onDefectsChanged();
    void onGradeConfirmed();
    void onCalibrateRequested();

    // -- 工具类（第 2 行工具栏）-------------------------------------------
    void onToolTriggered(QAction* action);
    void onRulerToggled(bool checked);
    void onShowTags();

    /// 「另存为」：导出 PNG / JPEG / BMP / TIFF + 同名 labelme JSON。
    void onExportAs();

    /// 标定线拉完：把像素长度换算成 mm/px 并落库。
    void onSpacingLineDrawn(double pixelLength);

    /// 清除人工间距标定（恢复 DICOM 标签 / 设备缺省）。
    void onClearSpacingCalibration();

    /// 构造完整评定文档（导出用）。
    ///
    /// 含几何 + 评片表单 + 视图状态 + 像素间距，同时仍是合法 labelme 文件。
    ReviewDocument buildReviewDocument() const;

    /// 把文档还原到界面（载入评定信息时调）。
    void applyReviewViewState(const ReviewViewState& view);

protected:
    void showEvent(QShowEvent* event) override;

    /// 监听画布视口的鼠标**释放**，把「单击缺陷框」变成一次安全的
    /// 复核操作弹窗（见 review_page.cpp 的说明）。
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void buildUi();
    /// 建两行工具栏。
    ///
    /// ⚠️ 返回值由调用方 `addWidget` 进布局 —— 本函数**只负责创建**。
    ///    早先的版本在这里 `setVisible(true)` 就返回了，工具栏因此从未
    ///    进入任何布局，界面上完全不显示（对象存在所以编译与测试都过）。
    /// @return 依次为「第 1 行 / 第 2 行」，非拥有指针。
    QList<QToolBar*> buildToolBars();
    void connectToolBars();
    void connectPanels();

    /// 把 QSettings 里存的界面偏好套到控件与画布上（构造期调一次）。
    void applyPersistedUiSettings();

    /// 载入一张影像的完整上下文（记录 + 缺陷 + 底图）。
    void loadRecord(qint64 imageId);

    /// 清空当前复核上下文，回到「什么都没打开」的状态。
    void clearContext();

    /// 把缺陷表刷成画布上的叠加框。
    void refreshOverlays();

    /// 跑一次画布操作并记进撤销栈（旋转 / 镜像 / 反相 / 对比度 / 自适应 …）。
    void runCanvasUndoable(const QString& text, const std::function<void()>& action);

    /// 取消三个工具按钮的勾选，画布进入「选择」态（点缺陷列表时调）。
    void clearActiveTool();

    /// 从 DB 记录里取像素间距（pixel_size_mm），未标定返回默认对象。
    dr::PixelSpacing spacingFromRecord(const QVariantMap& record) const;

    /// 未载入影像时提示并返回 false。
    bool requireImage(const QString& action);

    /// 载入评定文件时带进来的评片表单字段。
    ///
    /// ⚠️ 数据库里没有「定位」「备注选项」这两列 —— 它们是「评片说明」
    ///    对话框的字段，而那个对话框不在本期范围内。这里在内存里带着，
    ///    再次导出时原样写回，保证「载入 → 另存为」不会把别人的表单字段
    ///    悄悄抹掉。跨进程不持久，这一点记在 README 的已知限制里。
    ReviewForm importedForm_;

    MainWindow* mw_ = nullptr;
    Database* db_ = nullptr;
    Repository* repo_ = nullptr;

    // -- 控件 -------------------------------------------------------------
    QToolBar* bar_ = nullptr;
    dr::ImageCanvas* canvas_ = nullptr;
    dr::PropertyPanel* propertyPanel_ = nullptr;
    DefectPanel* defectPanel_ = nullptr;
    std::unique_ptr<ReviewImageLoader> loader_;

    dr::ToolBarBuilder::Actions actions_;

    // -- 数据 -------------------------------------------------------------
    /// 0 表示未选影像（与 Python 侧的 None 对齐）。
    qint64 imageId_ = 0;
    QVariantMap record_;
    dr::ImageData image_;
    dr::PixelSpacing spacing_;

    /// 原图尚未解码完时为 true —— 此时叠加框只是「大致位置」，
    /// 尺寸标注不可信（等 raw 到了会自动重刷）。
    bool awaitingRaw_ = false;

    /// 画布单击检测（见 eventFilter）：按下时的视口坐标 + 是否处于候选。
    QPointF canvasPressViewPos_;
    bool canvasClickPending_ = false;

    /// 画布右键检测（见 eventFilter）：右键弹出上下文菜单。
    QPointF canvasRightPressViewPos_;
    bool canvasRightClickPending_ = false;
};

}  // namespace weld