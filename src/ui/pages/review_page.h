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
}

class ReviewPage : public QWidget {
    Q_OBJECT

public:
    explicit ReviewPage(MainWindow* owner, QWidget* parent = nullptr);
    ~ReviewPage() override;


    // 载入指定影像（智能评片页、历史任务页跳转过来时调）
    void loadImage(qint64 imageId);

    // 页面被切进来时调
    void onEntered(bool hasRequestedImage);

    // 「另存为」：导出 PNG / JPEG / BMP / TIFF + 同名 labelme JSON
    void exportCurrent() { onExportAs(); }

    // 当前正在复核的影像 id；0 = 什么都没有（直接点导航进来的状态）
    qint64 currentImageId() const { return imageId_; }

    // 当前是否有未确认的缺陷改动（暂存）
    bool hasPendingChanges() const;

    // 处理未确认改动：弹「确认修改 / 放弃修改 / 取消」
    bool resolvePendingChanges(const QString& context);

    dr::ImageCanvas* canvas() const { return canvas_; }
    DefectPanel* defectPanel() const { return defectPanel_; }
    dr::PropertyPanel* propertyPanel() const { return propertyPanel_; }

    // 全部动作（供测试与快捷键自定义遍历）
    const dr::ToolBarBuilder::Actions& actions() const { return actions_; }

    // 工具栏
    QList<QToolBar*> toolBars() const { return {bar_}; }

    // 切主题后重画工具栏图标（图标颜色是构建期烘进 QPixmap 的）
    void refreshToolbarIcons();

    // 应用滚轮缩放步长（设置页改动时）
    void setZoomStepPercent(int percent);

signals:
    // 状态栏一句话提示
    void statusMessage(const QString& text);


private slots:
    // 视图类（第 1 行工具栏）
    void onFitInView();
    void onResetView();
    void onIncreaseContrast();
    void onDecreaseContrast();
    void onInvert();
    void onMirrorHorizontal();
    void onRotateCcw();
    void onRotateCw();

    // 交互
    void onCursorMoved(const QPointF& imagePos, int rawValue);
    void onCanvasOverlayClicked(const QPointF& imagePos, int index);
    void onCanvasOverlayDrawn(const QPointF& topLeft, const QPointF& bottomRight);
    void onCanvasOverlayMoved(int index, const QPointF& topLeft, const QPointF& bottomRight);
    void onCanvasOverlayResized(int index, const QPointF& topLeft, const QPointF& bottomRight);
    void onCanvasOverlayDoubleClicked(int index);
    void onCanvasOverlaysTransformed(int quarterTurns, bool flipH, bool flipV);

    // 画布上右键：弹出复核操作的上下文菜单
    void showOverlayContextMenu(int index, const QPoint& globalPos);

    // 数据
    void onPlaceholderReady(qint64 imageId, const QPixmap& pixmap);
    void onRawReady(qint64 imageId, const dr::ImageData& image,
                    const dr::PixelSpacing& spacing, const QVariantMap& tags,
                    int windowWidth, int windowLevel, const QString& failed);
    void onLoadFailed(qint64 imageId, const QString& reason);

    void onDefectsChanged();
    void onGradeConfirmed();

    // 工具类（第 2 行工具栏）
    void onToolTriggered(QAction* action);
    void onRulerToggled(bool checked);
    void onShowTags();

    // 「另存为」：导出 PNG / JPEG / BMP / TIFF + 同名 labelme JSON
    void onExportAs();

    // 构造完整评定文档（导出用）
    ReviewDocument buildReviewDocument() const;

    // 把文档还原到界面（载入评定信息时调）
    void applyReviewViewState(const ReviewViewState& view);

protected:
    void showEvent(QShowEvent* event) override;

    // 在鼠标释放时同步缺陷选中状态。
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void buildUi();
    // 建两行工具栏
    QList<QToolBar*> buildToolBars();
    void connectToolBars();
    void connectPanels();

    // 把 QSettings 里存的界面偏好套到控件与画布上（构造期调一次）
    void applyPersistedUiSettings();

    // 载入一张影像的完整上下文（记录 + 缺陷 + 底图）
    void loadRecord(qint64 imageId);

    // 清空当前复核上下文，回到「什么都没打开」的状态
    void clearContext();

    // 把缺陷表刷成画布上的叠加框
    void refreshOverlays();

    // 跑一次画布操作并记进撤销栈（旋转 / 镜像 / 反相 / 对比度 / 自适应 …）
    void runCanvasUndoable(const QString& text, const std::function<void()>& action);

    // 取消三个工具按钮的勾选，画布进入「选择」态（点缺陷列表时调）
    void clearActiveTool();

    // 未载入影像时提示并返回 false
    bool requireImage(const QString& action);

    ReviewForm importedForm_;

    MainWindow* mw_ = nullptr;
    Database* db_ = nullptr;
    Repository* repo_ = nullptr;

    QToolBar* bar_ = nullptr;
    dr::ImageCanvas* canvas_ = nullptr;
    dr::PropertyPanel* propertyPanel_ = nullptr;
    DefectPanel* defectPanel_ = nullptr;
    std::unique_ptr<ReviewImageLoader> loader_;

    dr::ToolBarBuilder::Actions actions_;

    qint64 imageId_ = 0;
    QVariantMap record_;
    dr::ImageData image_;
    dr::PixelSpacing spacing_;

    bool awaitingRaw_ = false;

    QPointF canvasPressViewPos_;
    bool canvasClickPending_ = false;

    QPointF canvasRightPressViewPos_;
    bool canvasRightClickPending_ = false;
};

}