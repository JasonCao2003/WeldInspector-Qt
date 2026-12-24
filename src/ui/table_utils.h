#pragma once

#include <QVector>

class QTableWidget;

namespace weld {

// 按内容估算的权重（Python 版的 _header_text + [max(2.0, len(...))]）
QVector<double> estimateColumnWeights(const QTableWidget* table, int count);

// 把表格列宽按比例压进当前可视宽度
void fitColumns(QTableWidget* table, const QVector<double>& weights = {},
                int minWidth = 44, int margin = 16);

// 「内容为主 + 填满剩余」的自适应列宽
void fitColumnsToContent(QTableWidget* table, int minWidth = 56, int margin = 16);

}
