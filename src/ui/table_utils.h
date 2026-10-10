// 表格列宽工具。
//
// 对应 Python 版 weldinspector/ui/table_utils.py。
// 侧栏里的表格列多、面板窄，直接用 Stretch 会把后面的列挤出可视区（表现为
// 「只看得见前两列，还要横向滚动」）。这里按**内容估算 + 比例分配**把列压进
// 可用宽度。
#pragma once

#include <QVector>

class QTableWidget;

namespace weld {

/// 按内容估算的权重（Python 版的 `_header_text` + `[max(2.0, len(...))]`）。
/// 表头为空的列按「列」两个字算，与 Python 的兜底字面量一致。
QVector<double> estimateColumnWeights(const QTableWidget* table, int count);

/// 把表格列宽按比例压进当前可视宽度。
///
/// @param table     目标表格。
/// @param weights   各列的相对权重（如 {3, 1, 1, 1.4, 1}）。空或长度与列数
///                  不符时按表头文字长度估算。
/// @param minWidth  单列最小宽度。
/// @param margin    给滚动条和边框留的余量。
void fitColumns(QTableWidget* table, const QVector<double>& weights = {},
                int minWidth = 44, int margin = 16);

/// 「内容为主 + 填满剩余」的自适应列宽。
///
/// 每列先按 表头 / 单元格文字 / 单元格控件（如快捷键录制框） 三者最宽的
/// 定基准；若总宽小于视口，把富余**按基准比例摊平填满**；若超出，则按比例
/// 压缩但不低于 minWidth（压不下就横向滚动）。列设成 Interactive，仍可拖动。
///
/// ⚠️ 表格尺寸变化后必须**重新调用**才会保持自适应。设置页用事件过滤器在
///    viewport 的 Resize / Show 时重跑它（见 SettingsPage::eventFilter）。
void fitColumnsToContent(QTableWidget* table, int minWidth = 56, int margin = 16);

}  // namespace weld
