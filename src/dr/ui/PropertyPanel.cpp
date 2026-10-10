#include "dr/ui/PropertyPanel.h"

#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

namespace weld::dr {

PropertyPanel::PropertyPanel(QWidget* parent) : QWidget(parent) { buildUi(); }

// -- 构建 --------------------------------------------------------------------

void PropertyPanel::buildUi() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    tabs_ = new QTabWidget(this);
    // ⚠️ 内置三页签已移除，右栏只剩一个外部页签（缺陷复核）。单页签的
    //    标签条纯属多余 —— 隐藏它，让侧栏看起来就是一块面板。
    //    页签机制本身保留：insertExternalTab / currentTab 仍可用，
    //    测试也依赖它。
    tabs_->tabBar()->hide();
    layout->addWidget(tabs_);
}

// -- 外部页签 ----------------------------------------------------------------

int PropertyPanel::insertExternalTab(int index, const QString& title, QWidget* page) {
    // ⚠️ page 为空必须提前返回：QTabWidget::insertTab(负索引, nullptr, ...)
    //    会把**上一个**页签移除掉，静默丢掉页签。
    if (page == nullptr || tabs_ == nullptr) return -1;

    // ⚠️ addTab 会 reparent —— 上层不该再持有 page 的所有权，
    //    否则析构时二次释放。
    const int clamped = qBound(0, index, tabs_->count());
    tabs_->insertTab(clamped, page, title);
    ++externalTabCount_;
    return clamped;
}

void PropertyPanel::setCurrentTab(int index) {
    if (tabs_ == nullptr) return;
    if (index < 0 || index >= tabs_->count()) return;
    tabs_->setCurrentIndex(index);
}

int PropertyPanel::currentTab() const {
    return tabs_ != nullptr ? tabs_->currentIndex() : -1;
}

}  // namespace weld::dr
