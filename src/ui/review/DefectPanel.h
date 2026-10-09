// 复核操作面板（属性面板「缺陷复核」页签的内容）。
//
// 从旧 review_page.cpp 的 buildSidePanel() 原样抽出。抽出来的原因：
// ReviewPage 合并 DR 工作台后会到 1600 行，而「缺陷 CRUD」与
// 「页面导航 / 影像加载」是两件独立的事。
//
// ⚠️ **所有改动都必须走 Repository**（modifyDefect / deleteDefect /
//    restoreDefect / addManualDefect / calibrate / updateImage）。
//    只有 Repository 知道怎么往 defect_change_log 追加审计记录，而那张表
//    在 schema.sql 里有触发器**只允许 INSERT**。本面板一旦自己发 UPDATE，
//    人工复核的审计链就断了 —— 那是这套系统存在的一半理由。
//
// ⚠️ 本面板**不持有**坐标变换，也不碰 ImageCanvas。它只：
//   入参 → setImage/setDefects，
//   出参 → signals（选中变化 / 新画框 / 标定请求 / 状态消息）。
//   画布与数据的同步由 ReviewPage 中转。
#pragma once

#include <QString>
#include <QUndoStack>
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
class QListWidget;
class QPushButton;
class QTableWidget;
class QTextEdit;

namespace weld {

class Database;
class Repository;

/// 缺陷等级可选值（1 最严重）。与 Web 端一致。
inline constexpr int kReviewSeverities[] = {1, 2, 3, 4};

/// 复核操作面板。
class DefectPanel : public QWidget {
    Q_OBJECT

public:
    explicit DefectPanel(QWidget* parent = nullptr);

    /// 注入数据层。任一为空时面板进入只读（禁用所有写操作）。
    void setDataLayer(Database* db, Repository* repo);

    /// 载入一张影像的复核上下文。
    ///
    /// @param record image_record 整行。
    /// @param defects 该影像的全部缺陷（含已删除，取决于 includeDeleted）。
    void setImage(const QVariantMap& record, const QVector<QVariantMap>& defects);

    /// 清空（换影像前的过渡态）。
    void clear();

    /// 重新拉缺陷（任何写操作之后调用）。
    void reloadDefects();

    /// 把缺陷表刷新成 overlay（供画布渲染）。
    ///
    /// @param spacing 已标定的像素间距；未标定时 overlay 的尺寸标注为空。
    QVector<dr::DefectOverlay> toOverlays(const dr::PixelSpacing* spacing) const;

    /// 当前选中缺陷在 defects_ 里的下标；-1 表示未选。
    int selectedIndex() const { return selected_; }

    /// 全部缺陷（含已删除，取决于勾选状态）。
    const QVector<QVariantMap>& defects() const { return defects_; }

    /// 有效缺陷数（不计已删除）。
    int activeDefectCount() const;

    /// 当前选中的评定结论（合格 / 返修 / 报废 / 待定）。
    /// 导出评定文档时要写进 review.qualityGrade。
    QString grade() const;

    /// 把评定结论恢复到下拉框（载入评定信息时调）。
    ///
    /// @param grade **存储值**（core/rules.h 的中文常量），不是译文。
    void setGrade(const QString& grade);

    /// 存储值 → 当前语言的显示名。
    static QString gradeDisplayName(const QString& storedGrade);

    /// 把「缺陷类别 / 等级 / 备注」三个控件里尚未提交的值写库。
    ///
    /// @return 是否发生了写入。
    ///
    /// ⚠️ 复核员习惯「改完立刻翻下一张」。若翻页时只在控件里改了就走，
    ///    那次修改会随控件销毁而丢失 —— 而且**没有任何提示**。
    bool commitPendingEdits();

    /// 选中某一行（画布点选框时反向同步）。
    ///
    /// @param scrollToRow true 时把表格滚到该行 —— 画布上选中的框可能在
    ///        屏幕外，不滚的话用户看不到选中态。
    void setSelectedIndex(int index, bool scrollToRow);

    /// 当前选中的缺陷整行；未选返回 nullopt。
    std::optional<QVariantMap> currentDefect() const;

    /// 把第 index 条缺陷的框移到 viewRect（**视图**坐标）。
    ///
    /// 画布上拖动框是最常用的复核动作 —— AI 框偏了 10 像素，
    /// 复核员拖一下比重输四个数字快得多。坐标反算（旋转 / 镜像）在这里做。
    ///
    /// @param reason 变更理由，写进审计记录。
    /// @return 是否成功。
    bool moveDefect(int index, const dr::DefectOverlay& viewRect, const QString& reason);

    /// 删除第 index 条缺陷（软删，进审计）。
    bool deleteDefectAt(int index, const QString& reason);

    /// 恢复第 index 条被软删的缺陷。
    bool restoreDefectAt(int index, const QString& reason);

    /// 追加一条人工缺陷（补录漏检）。
    ///
    /// @param viewBox 视图坐标的框（内部反算回数据层坐标）。
    /// @return 新缺陷的 result_id；失败返回 0。
    qint64 addDefect(const QString& className, const dr::DefectOverlay& viewBox,
                     const QString& comment);

    /// 当前画布上的几何变换量（旋转 / 镜像），用于坐标反算。
    void setViewTransform(int quarterTurns, bool flipHorizontal, bool flipVertical);

    /// 视图坐标 → 数据层（原始图像）坐标。
    ///
    /// 公开出来是因为补录漏检时也要用：用户在**当前视图**上拖出的框，
    /// 存进 DB 前必须反算回原始坐标。
    ///
    /// @param sourceSize 原始影像尺寸（未旋转）。传空则用 setViewTransform
    ///        记录的值。
    dr::DefectOverlay viewToDataSpace(const dr::DefectOverlay& overlay, int quarterTurns,
                                      bool flipHorizontal, bool flipVertical) const;

    /// 告知原始影像尺寸（供坐标反算）。
    void setSourceSize(int width, int height);

signals:
    /// 选中行变化（表格 → 画布）。
    void selectionChanged(int index);

    /// 用户在表格里点了「删除误检」等按钮后，缺陷集已变。
    void defectsChanged();

    /// 用户确认了整张图的评定结论。
    void gradeConfirmed();

    /// 请求像素间距标定（由 ReviewPage 弹对话框）。
    void calibrateRequested();

    /// 导入 labelme JSON。
    void importRequested();

    /// 导出 labelme JSON。
    void exportRequested();

    /// 变更历史。
    void changelogRequested();

    /// 一句话状态提示（转发到状态栏）。
    void statusMessage(const QString& text);

private slots:
    void onRowClicked(int row, int column);
    void onApplyModify();
    void onApplyDelete();
    void onApplyRestore();
    void onAddDefectClicked();
    void onEditBox();
    void onConfirmReview();
    void onShowDeletedToggled(bool checked);
    void onCalibrate();
    void onImport();
    void onExport();
    void onChangelog();

private:
    void buildUi();
    /// 缺陷类别下拉框（每次载入影像后重载 —— 类别可能被其它页面改过）。
    void reloadClasses();
    /// 等级建议（judgeImage 只在内存算，不落库 —— 要人工点确认才算数）。
    void updateGradeSuggestion();
    /// 载入已存的评定结论。
    void loadGrade(const QVariantMap& record);
    /// 没选中缺陷时弹提示并返回 false。
    bool requireSelection();
    /// 当前操作人（app_setting.operator）。写进每一条变更记录。
    QString operatorName() const;
    /// 变更之后统一收尾。
    void afterChange();
    /// 缺陷表 → 表格。
    void refreshTable();

    /// 叠加框的原始坐标反算（把当前视图坐标换回数据层坐标）。
    ///
    /// ⚠️ 视图变换后数据库里存的仍是**原始图像坐标**。反算必须与
    ///    ImageCanvas 的映射严格互逆，否则保存回去的框会累积漂移。
    dr::DefectOverlay toDataSpace(const dr::DefectOverlay& overlay) const;

    Database* db_ = nullptr;
    Repository* repo_ = nullptr;

    qint64 imageId_ = 0;
    QVariantMap record_;
    QVector<QVariantMap> defects_;
    int selected_ = -1;

    /// 当前视图变换（用于 toOverlays / toDataSpace）。
    int quarterTurns_ = 0;
    bool flipHorizontal_ = false;
    bool flipVertical_ = false;
    int sourceWidth_ = 0;
    int sourceHeight_ = 0;

    // -- 控件 -------------------------------------------------------------
    QTableWidget* table_ = nullptr;
    QComboBox* comboClass_ = nullptr;
    QComboBox* comboSeverity_ = nullptr;
    QTextEdit* textReason_ = nullptr;
    QComboBox* comboGrade_ = nullptr;
    QLabel* labelGradeSuggest_ = nullptr;
    QLabel* labelStatus_ = nullptr;
    QCheckBox* checkShowDeleted_ = nullptr;
};

}  // namespace weld