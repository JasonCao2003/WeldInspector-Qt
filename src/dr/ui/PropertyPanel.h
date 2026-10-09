// 右侧属性面板：QTabWidget 三个页签（Prompt §3.4）。
//
//   1. 评片信息 —— 标准下拉 / 合格·不合格单选 / 两个计数区
//   2. 图片工具 —— 图像尺寸、位深、像素间距、当前 W/L、黑度读数、标注列表
//   3. 设置     —— 主题、语言、默认像素间距、十字光标、同步标尺、快捷键
//
// ⚠️ 「评片信息」页的**标准下拉与「评片说明」对话框双向绑定**：
//    对话框改了标准，这里要跟着变；这里改了，对话框打开时也要是新的。
//    绑定关系由 MainWindow 中转（两边都只发信号、不直接持有对方）。
#pragma once

#include <QWidget>

#include "dr/core/ImageData.h"
#include "dr/core/PixelSpacing.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QListWidget;
class QRadioButton;
class QTabWidget;

namespace weld::dr {

/// 右侧三页签属性面板。
class PropertyPanel : public QWidget {
    Q_OBJECT

public:
    explicit PropertyPanel(QWidget* parent = nullptr);

    /// 插入一个外部页签（由上层注入，如「缺陷复核」面板）。
    ///
    /// ⚠️ PropertyPanel **不认识**缺陷表、也不认识 Repository ——
    ///    DR 子系统必须保持与数据库无关，它只提供插槽。这样 `src/dr/`
    ///    能整体复用到别的项目，而复核页的 DB 逻辑留在 `src/ui/review/`。
    ///
    /// @param index 插入位置（0 = 最前）。
    /// @param title 页签标题。
    /// @param page  页签内容（**非拥有**：加进 tabs_ 后由 Qt 管生命周期）。
    /// @return 新页签的下标；page 为空时返回 -1。
    int insertExternalTab(int index, const QString& title, QWidget* page);

    /// 切到指定页签。索引非法时忽略。
    void setCurrentTab(int index);

    /// 当前页签下标。
    int currentTab() const;

    /// 外部页签个数（不含内置的 3 个）。
    int externalTabCount() const { return externalTabCount_; }

    // -- 评片信息 ----------------------------------------------------------

    /// 选中的评片标准（如 "NB/T 47013.2-2015"）。
    QString standard() const;

    /// 全部候选标准。「评片说明」对话框从同源取列表 ——
    /// 两处各写一份候选表，改了一处另一处就悄悄对不上了。
    QStringList standards() const;
    void setStandard(const QString& standard);

    /// 结论：true = 合格，false = 不合格。
    bool isQualified() const;
    void setQualified(bool qualified);

    /// 缺陷标记数（截图里的第一个计数）。
    void setDefectCount(int count);

    /// 不合项数（截图里的第二个计数）。
    void setNonConformCount(int count);

    // -- 图片工具 ----------------------------------------------------------

    /// 用影像刷新「图片工具」页。
    void setImage(const ImageData* image);

    /// 更新当前 W/L 读数。
    void setWindowLevel(int windowWidth, int windowLevel);

    /// 更新黑度读数（未测量时给提示文案）。
    /// 显示黑度的前提条件状态（「间距已标定」/「间距未标定」）。
    ///
    /// 名字保留 DensityReading 以免动到调用点；但**它不再是读数** ——
    /// 电子黑度计工具已移除，这里只报告黑度还能不能算。
    void setDensityReading(const QString& text);

    /// 设置标注列表（每项为 "<定性> @ <位置>"）。空列表会清空。
    void setAnnotationLabels(const QStringList& labels);

    /// 当前选中的标注下标；-1 表示未选。
    int selectedAnnotation() const;

    // -- 设置 --------------------------------------------------------------

    bool isDarkTheme() const;
    void setDarkTheme(bool dark);

    /// 语言代码："zh-TW" / "zh-CN" / "en"。
    QString language() const;
    void setLanguage(const QString& language);

    double defaultPixelSpacing() const;
    void setDefaultPixelSpacing(double millimeters);

    bool isCrosshairVisible() const;
    void setCrosshairVisible(bool visible);

    bool isRulerSyncEnabled() const;
    void setRulerSyncEnabled(bool enabled);

signals:
    void standardChanged(const QString& standard);
    void qualifiedChanged(bool qualified);
    void annotationSelected(int index);
    void darkThemeChanged(bool dark);
    void languageChanged(const QString& language);
    void defaultPixelSpacingChanged(double millimeters);
    void crosshairVisibleChanged(bool visible);
    void rulerSyncChanged(bool enabled);
    void shortcutsRequested();

private:
    void buildUi();
    QWidget* buildReviewTab();
    QWidget* buildImageTab();
    QWidget* buildSettingsTab();
    /// 建立一个「标题 + 大号数字」的计数区（截图里的 `1` 与 `0`）。
    QGroupBox* buildCounterBox(const QString& title, QLabel** valueLabel);

    QTabWidget* tabs_ = nullptr;
    int externalTabCount_ = 0;

    // 评片信息
    QComboBox* comboStandard_ = nullptr;
    QRadioButton* radioQualified_ = nullptr;
    QRadioButton* radioUnqualified_ = nullptr;
    QLabel* labelDefectCount_ = nullptr;
    QLabel* labelNonConformCount_ = nullptr;

    // 图片工具
    QLabel* labelSize_ = nullptr;
    QLabel* labelBitDepth_ = nullptr;
    QLabel* labelSpacing_ = nullptr;
    QLabel* labelWindowLevel_ = nullptr;
    QLabel* labelDensity_ = nullptr;
    QListWidget* listAnnotations_ = nullptr;

    // 设置
    QCheckBox* checkDark_ = nullptr;
    QComboBox* comboLanguage_ = nullptr;
    QDoubleSpinBox* spinSpacing_ = nullptr;
    QCheckBox* checkCrosshair_ = nullptr;
    QCheckBox* checkRuler_ = nullptr;
};

}  // namespace weld::dr