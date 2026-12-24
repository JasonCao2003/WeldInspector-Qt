#include "dr/ui/TagViewerDialog.h"

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace weld::dr {
namespace {

enum Column { kColTag = 0, kColVr, kColName, kColZh, kColValue, kColCount };

constexpr int kRoleGroup = Qt::UserRole + 1;

}

TagViewerDialog::TagViewerDialog(QWidget* parent) : QDialog(parent) {
    buildUi();
}

void TagViewerDialog::buildUi() {
    setWindowTitle(QStringLiteral("DICOM Tag 信息"));
    resize(820, 560);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    auto* summaryLabel = new QLabel(this);
    summaryLabel->setObjectName(QStringLiteral("tagSummary"));
    summaryLabel->setWordWrap(true);
    root->addWidget(summaryLabel);

    auto* searchRow = new QHBoxLayout;
    searchRow->setSpacing(4);
    auto* icon = new QLabel(this);
    icon->setPixmap(style()->standardIcon(QStyle::SP_FileDialogContentsView).pixmap(16, 16));
    searchRow->addWidget(icon);

    editSearch_ = new QLineEdit(this);
    editSearch_->setPlaceholderText(QStringLiteral("搜索字段名或值…"));
    editSearch_->setClearButtonEnabled(true);
    connect(editSearch_, &QLineEdit::textChanged, this, &TagViewerDialog::onSearchChanged);
    searchRow->addWidget(editSearch_, 1);

    auto* copyValue = new QPushButton(QStringLiteral("复制选中值"), this);
    copyValue->setToolTip(QStringLiteral("把选中行的值复制到剪贴板"));
    connect(copyValue, &QPushButton::clicked, this, &TagViewerDialog::onCopyValue);
    searchRow->addWidget(copyValue);

    auto* copyAll = new QPushButton(QStringLiteral("复制全部"), this);
    copyAll->setToolTip(QStringLiteral("把整张 Tag 表按「名=值」逐行复制，便于贴进报告"));
    connect(copyAll, &QPushButton::clicked, this, &TagViewerDialog::onCopyAll);
    searchRow->addWidget(copyAll);
    root->addLayout(searchRow);

    tree_ = new QTreeWidget(this);
    tree_->setColumnCount(kColCount);
    tree_->setHeaderLabels({QStringLiteral("(Group,Element)"), QStringLiteral("VR"),
                            QStringLiteral("名称"), QStringLiteral("中文名"),
                            QStringLiteral("值")});
    tree_->setRootIsDecorated(true);
    tree_->setAlternatingRowColors(true);
    tree_->setUniformRowHeights(true);
    tree_->header()->setSectionResizeMode(kColValue, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(kColTag, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(kColVr, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(kColName, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(kColZh, QHeaderView::ResizeToContents);
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem*, int) {
        onCopyValue();
    });
    root->addWidget(tree_, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    if (QPushButton* closeButton = buttons->button(QDialogButtonBox::Close)) {
        closeButton->setText(QStringLiteral("关闭"));
    }
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);
}

void TagViewerDialog::setTags(const QVariantMap& tags, const QString& summary) {
    if (auto* label = findChild<QLabel*>(QStringLiteral("tagSummary"))) {
        label->setText(summary);
    }
    rebuildTree(tags);
}

void TagViewerDialog::rebuildTree(const QVariantMap& tags) {
    tree_->clear();
    placeholder_ = nullptr;

    if (tags.isEmpty()) {
        auto* item = new QTreeWidgetItem(tree_);
        item->setText(kColName, QStringLiteral("(无 Tag 数据)"));
        item->setText(kColValue,
                      QStringLiteral("该文件不是 DICOM，或没有读出任何 Tag"));
        placeholder_ = item;
        return;
    }

    QMap<QString, QTreeWidgetItem*> groups;
    for (auto it = tags.constBegin(); it != tags.constEnd(); ++it) {
        const QVariantMap entry = it.value().toMap();
        const QString group = entry.value(QStringLiteral("group")).toString();
        if (group.isEmpty()) continue;

        if (!groups.contains(group)) {
            auto* node = new QTreeWidgetItem(tree_);
            node->setText(kColTag, QStringLiteral("(%1)").arg(group));
            node->setData(kColTag, kRoleGroup, true);
            node->setFirstColumnSpanned(true);
            groups.insert(group, node);
        }

        auto* item = new QTreeWidgetItem(groups.value(group));
        item->setText(kColTag, QStringLiteral("(%1,%2)")
                                  .arg(group)
                                  .arg(entry.value(QStringLiteral("element")).toString()));
        item->setText(kColVr, entry.value(QStringLiteral("vr")).toString());
        const QString name = entry.value(QStringLiteral("name")).toString();
        item->setText(kColName, name.isEmpty() ? it.key() : name);
        item->setText(kColZh, entry.value(QStringLiteral("name_zh")).toString());
        item->setText(kColValue, entry.value(QStringLiteral("value")).toString());
        item->setToolTip(kColValue, item->text(kColValue));
    }

    for (QTreeWidgetItem* node : groups) node->setExpanded(true);
}

void TagViewerDialog::onSearchChanged(const QString& text) {
    applyFilter(tree_->topLevelItem(0));
    for (int i = 1; i < tree_->topLevelItemCount(); ++i) {
        applyFilter(tree_->topLevelItem(i));
    }
}

void TagViewerDialog::applyFilter(QTreeWidgetItem* parent) {
    if (parent == nullptr) return;

    const QString keyword = editSearch_->text().trimmed();
    for (int i = 0; i < parent->childCount(); ++i) {
        QTreeWidgetItem* child = parent->child(i);
        const bool isGroup = child->data(kColTag, kRoleGroup).toBool();
        if (isGroup) {
            applyFilter(child);
        }
    }

    if (keyword.isEmpty()) {
        parent->setHidden(false);
        parent->setExpanded(true);
        return;
    }

    bool selfHit = parent->text(kColName).contains(keyword, Qt::CaseInsensitive) ||
                   parent->text(kColZh).contains(keyword, Qt::CaseInsensitive) ||
                   parent->text(kColValue).contains(keyword, Qt::CaseInsensitive);
    bool childHit = false;
    for (int i = 0; i < parent->childCount(); ++i) {
        applyFilter(parent->child(i));
        if (!parent->child(i)->isHidden()) childHit = true;
    }

    parent->setHidden(!(selfHit || childHit));
    if (childHit) parent->setExpanded(true);
}

void TagViewerDialog::onCopyValue() {
    QTreeWidgetItem* item = tree_->currentItem();
    if (item == nullptr || item->data(kColTag, kRoleGroup).toBool()) {
        QMessageBox::information(this, QStringLiteral("复制"), QStringLiteral("请先选中一个字段行。"));
        return;
    }
    QApplication::clipboard()->setText(item->text(kColValue));
    emit statusMessage(QStringLiteral("已复制：%1").arg(item->text(kColName)));
}

void TagViewerDialog::onCopyAll() {
    QStringList lines;
    for (int groupIndex = 0; groupIndex < tree_->topLevelItemCount(); ++groupIndex) {
        QTreeWidgetItem* group = tree_->topLevelItem(groupIndex);
        for (int i = 0; i < group->childCount(); ++i) {
            QTreeWidgetItem* item = group->child(i);
            lines << QStringLiteral("%1 = %2").arg(item->text(kColName), item->text(kColValue));
        }
    }
    if (lines.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("复制全部"), QStringLiteral("没有可复制的字段。"));
        return;
    }
    QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
    QMessageBox::information(this, QStringLiteral("复制全部"),
                             QStringLiteral("已复制 %1 个字段到剪贴板。").arg(lines.size()));
}

}