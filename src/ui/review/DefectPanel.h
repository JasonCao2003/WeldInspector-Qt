// 复核面板（属性面板「缺陷复核」页签的内容）。
//
// 布局（右栏只此一块）：
//   1. 缺陷列表 —— 表格（导入入口已移除）
//   2. 确认修改 —— 未确认计数 +「确认修改」按钮
//   3. 质量等级 —— 评片标准 + 评定结论 + 规则建议 + 确认评定
//
// ⚠️ **暂存模型**：所有缺陷改动（移动/缩放/类别/等级/超标/来源/新增/删除/恢复）
//    先在**内存**里改（`defects_` 是工作副本），Ctrl+Z / Ctrl+Y 在内存里
//    撤销 / 重做；点「确认修改」才一次性写库。写库后清空撤销栈（不能再撤）。
//    未确认的 `defects_` 与 `committed_`（上次落库快照）不同即为「有未确认改动」。
//
// ⚠️ 写库一律走 Repository（modifyDefect / deleteDefect / restoreDefect /
//    addManualDefect）—— 审计链（defect_change_log 只允许 INSERT）照旧保留。
//    本面板自己不发 SQL。
//
// ⚠️ 本面板**不持有**坐标变换，也不碰 ImageCanvas。画布与数据的同步由
//    ReviewPage 中转。
#pragma once

#include <QString>
#include <QVariantMap>
#include <QVector>
#include <QWidget>

#include <optional>

#include "db/repository.h"
#include "dr/core/PixelSpacing.h"
#include "dr/model/DefectOverlay.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSlider;
class QTableWidget;
class QUndoStack;

namespace weld {

class Database;
class Repository;

/// 复核面板。
class DefectPanel : public QWidget {
    Q_OBJECT

public:
    explicit DefectPanel(QWidget* parent = nullptr);
    ~DefectPanel() override;

    /// 注入数据层。任一为空时面板进入只读（禁用所有写操作）。
    void setDataLayer(Database* db, Repository* repo);

    /// 载入一张影像的复核上下文（同时重置暂存基线与撤销栈）。
    void setImage(const QVariantMap& record, const QVector<QVariantMap>& defects);

    /// 清空（换影像前的过渡态）。
    void clear();

    /// 重新拉缺陷（改用「已落库快照」重建工作副本；会丢弃未确认改动）。
    void reloadDefects();

    /// 把缺陷表刷新成 overlay（供画布渲染）。用的是**工作副本**（含未确认改动）。
    QVector<dr::DefectOverlay> toOverlays(const dr::PixelSpacing* spacing) const;

    /// 当前选中缺陷在 defects_ 里的下标；-1 表示未选。
    int selectedIndex() const { return selected_; }

    /// 工作副本（含未确认改动）。导出 / 画布都用它。
    const QVector<QVariantMap>& defects() const { return defects_; }

    /// 有效缺陷数（不计已删除）。
    int activeDefectCount() const;

    // -- 暂存 / 确认 -------------------------------------------------------

    /// 是否有未确认改动。
    bool hasPendingChanges() const { return defects_ != committed_; }

    /// 把未确认改动一次性写库（走 Repository）。成功后清空撤销栈。
    void confirmChanges();

    /// 丢弃未确认改动，回到上次落库快照。
    void discardChanges();

    /// 撤销栈回调：直接替换工作副本（由 SnapshotCommand 调用）。
    void applyStagedSnapshot(const QVector<QVariantMap>& snapshot);

    QUndoStack* undoStack() const { return undo_; }

    // -- 质量等级 ----------------------------------------------------------

    QString grade() const;
    void setGrade(const QString& grade);
    static QString gradeDisplayName(const QString& storedGrade);

    QString standard() const;
    void setStandard(const QString& standard);

    // -- 选择 / 编辑 -------------------------------------------------------

    void setSelectedIndex(int index, bool scrollToRow);
    std::optional<QVariantMap> currentDefect() const;

    /// 弹出复核操作对话框编辑第 index 条缺陷（点击画布缺陷 / 双击列表行）。
    void openEditor(int index);

    /// 把第 index 条缺陷的框移到 viewRect（**视图**坐标）—— 暂存，不落库。
    bool moveDefect(int index, const dr::DefectOverlay& viewRect, const QString& reason);

    /// 删除第 index 条缺陷（暂存软删）。
    bool deleteDefectAt(int index, const QString& reason);

    /// 恢复第 index 条被软删的缺陷（暂存）。
    bool restoreDefectAt(int index, const QString& reason);

    /// 追加一条人工缺陷（补录漏检）—— 暂存，返回临时 id（负数）。
    /// @param severity  复核对话框里选的等级；nullopt = 未定级。
    /// @param overLimit 复核对话框里选的超标；nullopt = 未定级。
    /// @param source    来源（AI / MANUAL / REVIEW）；空串按 MANUAL。
    qint64 addDefect(const QString& className, const dr::DefectOverlay& viewBox,
                     const QString& comment, std::optional<int> severity = std::nullopt,
                     std::optional<bool> overLimit = std::nullopt,
                     const QString& source = QString());

    /// 全局隐藏 / 显示叠加框（只影响画布显示，不落库）。
    void setOverlaysHidden(bool hidden);
    bool overlaysHidden() const { return hideOverlays_; }

    /// 设置类别过滤（空 = 全部）。列表与画布同步。
    void setClassFilter(const QString& className);

    /// 当前画布上的几何变换量（旋转 / 镜像），用于坐标反算。
    void setViewTransform(int quarterTurns, bool flipHorizontal, bool flipVertical);

    dr::DefectOverlay viewToDataSpace(const dr::DefectOverlay& overlay, int quarterTurns,
                                      bool flipHorizontal, bool flipVertical) const;

    void setSourceSize(int width, int height);

signals:
    void selectionChanged(int index);
    /// 用户点/双击了缺陷列表的某一行（区别于画布选中）。
    /// 复核页据此取消工具栏的工具勾选（进入「选择」态）。
    void listRowClicked(int index);
    void defectsChanged();
    void gradeConfirmed();
    void exportRequested();
    void statusMessage(const QString& text);
    void overlayOpacityChanged(int percent);
    /// 未确认改动状态变化（供页面禁用/启用出口）。
    void pendingChangesChanged(bool pending);

private slots:
    void onRowClicked(int row, int column);
    void onRowDoubleClicked(int row, int column);
    void onConfirmReview();
    void onConfirmChanges();
    void onShowDeletedToggled(bool checked);
    void onFilterChanged();
    void onHideOverlaysToggled(bool checked);
    void onExport();
    void onUndoStackChanged();

private:
    void buildUi();
    void updateGradeSuggestion();
    void loadGrade(const QVariantMap& record);
    QString operatorName() const;
    void refreshTable();
    void reloadFilter();
    void emitPendingChanged();

    Database* db_ = nullptr;
    Repository* repo_ = nullptr;

    qint64 imageId_ = 0;
    QVariantMap record_;

    /// **工作副本**（含未确认改动）。
    QVector<QVariantMap> defects_;
    /// 上次落库快照（确认 / 载入时更新）。
    QVector<QVariantMap> committed_;
    /// 新增行的临时 id（负数，确认时换成真 id）。
    qint64 nextTempId_ = -1;

    int selected_ = -1;

    QVector<int> rows_;
    QString classFilter_;
    bool hideOverlays_ = false;

    QUndoStack* undo_ = nullptr;

    int quarterTurns_ = 0;
    bool flipHorizontal_ = false;
    bool flipVertical_ = false;
    int sourceWidth_ = 0;
    int sourceHeight_ = 0;

    QTableWidget* table_ = nullptr;
    QComboBox* comboFilter_ = nullptr;
    QCheckBox* checkHideOverlays_ = nullptr;
    QSlider* sliderOpacity_ = nullptr;
    QLabel* labelPending_ = nullptr;
    QPushButton* buttonConfirmChanges_ = nullptr;
    QComboBox* comboStandard_ = nullptr;
    QComboBox* comboGrade_ = nullptr;
    QLabel* labelGradeSuggest_ = nullptr;
    QLabel* labelStatus_ = nullptr;
    QCheckBox* checkShowDeleted_ = nullptr;
};

}  // namespace weld
