// 右侧属性面板：一个 QTabWidget 容器，只承载**上层注入**的页签。
//
// ⚠️ 原本内置三页签（评片信息 / 图片工具 / 设置）。已移除 ——
//    人工复核的右栏只保留「缺陷列表 + 质量等级」（由 DefectPanel 提供）；
//    语言设置移到左侧「设置」页（SettingsPage）。DR 子系统因此回到
//    「只提供插槽、不认识数据库/应用设置」的定位。
#pragma once

#include <QWidget>

class QTabWidget;

namespace weld::dr {

/// 右侧属性面板（外部页签容器）。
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

    /// 外部页签个数（不含内置页签 —— 内置页签已全部移除）。
    int externalTabCount() const { return externalTabCount_; }

private:
    void buildUi();

    QTabWidget* tabs_ = nullptr;
    int externalTabCount_ = 0;
};

}  // namespace weld::dr
