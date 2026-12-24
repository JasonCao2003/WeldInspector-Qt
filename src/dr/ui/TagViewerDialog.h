#pragma once

#include <QDialog>

#include <QVariantMap>

class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

namespace weld::dr {

class TagViewerDialog : public QDialog {
    Q_OBJECT

public:
    explicit TagViewerDialog(QWidget* parent = nullptr);

    // 载入一张影像的 Tag 表
    void setTags(const QVariantMap& tags, const QString& summary);

private slots:
    void onSearchChanged(const QString& text);

    void onCopyValue();
    void onCopyAll();

private:
    void buildUi();
    // 建一棵树：Group → 字段
    void rebuildTree(const QVariantMap& tags);
    // 递归设置可见性（搜索过滤）
    void applyFilter(QTreeWidgetItem* parent);

signals:
    // 状态提示（由 ReviewPage 转发到状态栏）
    void statusMessage(const QString& text);

private:
    QLineEdit* editSearch_ = nullptr;
    QTreeWidget* tree_ = nullptr;
    QTreeWidgetItem* placeholder_ = nullptr;
};

}