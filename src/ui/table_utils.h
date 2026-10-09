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

}  // namespace weld