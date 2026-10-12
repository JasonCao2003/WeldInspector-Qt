// DICOM Tag 查看器（Prompt 工具栏第 20 项，`Ctrl+T`）。
//
// 树形展示 (Group,Element) / VR / 名称 / 中文名 / 值，支持搜索与复制。
//
// ⚠️ 数据来源是 `dr/io/RawDecoder` 解码时采集的 Tag 扁平表，**不是**重新
//    解析文件 —— 那要再读一遍 32MB 的 DICOM，而复核时可能连开几十张片。
//    RawDecoder 会遍历**全部**元素（不再有白名单），文本值按 (0008,0005)
//    字符集转码，中文名取自仓库根的「Dicom源信息.xlsx」。
#pragma once

#include <QDialog>

#include <QVariantMap>

class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

namespace weld::dr {

/// Tag 查看对话框。
class TagViewerDialog : public QDialog {
    Q_OBJECT

public:
    explicit TagViewerDialog(QWidget* parent = nullptr);

    /// 载入一张影像的 Tag 表。
    ///
    /// @param tags   RawDecoder 采集的**全部** DICOM 元素。
    /// @param summary 顶部摘要（文件名 / 尺寸 / 位深 / 间距）。
    void setTags(const QVariantMap& tags, const QString& summary);

private slots:
    void onSearchChanged(const QString& text);

    void onCopyValue();
    void onCopyAll();

private:
    void buildUi();
    /// 建一棵树：Group → 字段。
    void rebuildTree(const QVariantMap& tags);
    /// 递归设置可见性（搜索过滤）。
    void applyFilter(QTreeWidgetItem* parent);

signals:
    /// 状态提示（由 ReviewPage 转发到状态栏）。
    void statusMessage(const QString& text);

private:
    QLineEdit* editSearch_ = nullptr;
    QTreeWidget* tree_ = nullptr;
    QTreeWidgetItem* placeholder_ = nullptr;
};

}  // namespace weld::dr