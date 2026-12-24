#pragma once

#include <QWidget>

class QTabWidget;

namespace weld::dr {

class PropertyPanel : public QWidget {
    Q_OBJECT

public:
    explicit PropertyPanel(QWidget* parent = nullptr);

    // 插入一个外部页签（由上层注入，如「缺陷复核」面板）
    int insertExternalTab(int index, const QString& title, QWidget* page);

    // 切到指定页签
    void setCurrentTab(int index);

    // 当前页签下标
    int currentTab() const;

    // 外部页签个数（不含内置页签 —— 内置页签已全部移除）
    int externalTabCount() const { return externalTabCount_; }

private:
    void buildUi();

    QTabWidget* tabs_ = nullptr;
    int externalTabCount_ = 0;
};

}
