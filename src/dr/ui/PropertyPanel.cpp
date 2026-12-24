#include "dr/ui/PropertyPanel.h"

#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

namespace weld::dr {

PropertyPanel::PropertyPanel(QWidget* parent) : QWidget(parent) { buildUi(); }


void PropertyPanel::buildUi() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    tabs_ = new QTabWidget(this);
    tabs_->tabBar()->hide();
    layout->addWidget(tabs_);
}


int PropertyPanel::insertExternalTab(int index, const QString& title, QWidget* page) {
    if (page == nullptr || tabs_ == nullptr) return -1;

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

}
