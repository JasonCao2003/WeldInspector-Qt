#include "ui/table_utils.h"

#include <QHeaderView>
#include <QTableWidget>
#include <QTableWidgetItem>

#include <algorithm>
#include <numeric>

namespace weld {
namespace {

QString headerText(const QTableWidget* table, int index) {
    const QTableWidgetItem* item = table->horizontalHeaderItem(index);
    return item ? item->text() : QStringLiteral("列");
}

}  // namespace

QVector<double> estimateColumnWeights(const QTableWidget* table, int count) {
    QVector<double> weights;
    weights.reserve(count);
    for (int i = 0; i < count; ++i) {
        // 下限 2.0：单字表头（如「#」）按字数算会窄到点不开。
        weights.append(std::max(2.0, double(headerText(table, i).size())));
    }
    return weights;
}

void fitColumns(QTableWidget* table, const QVector<double>& weights, int minWidth, int margin) {
    if (table == nullptr) return;
    const int count = table->columnCount();
    if (count == 0) return;

    const QVector<double> effective =
        (weights.size() == count) ? weights : estimateColumnWeights(table, count);

    // 视口比「每列 minWidth」还窄时以后者为准：宁可出滚动条，也不要把列压到
    // 点不开 —— 侧栏折叠就是这个场景。
    const int available =
        std::max(table->viewport()->width() - margin, count * minWidth);
    // sum() or 1.0：全 0 权重时 Python 会 fallback 到 1.0（避免除零）。
    double totalWeight = std::accumulate(effective.begin(), effective.end(), 0.0);
    if (totalWeight == 0.0) totalWeight = 1.0;

    QHeaderView* header = table->horizontalHeader();
    header->setSectionResizeMode(QHeaderView::Fixed);
    // 先按权重分配，再把富余/不足补给权重最大的列（round-off 的那几像素）
    QVector<int> widths;
    widths.reserve(count);
    for (double weight : effective) {
        widths.append(std::max(minWidth, int(available * weight / totalWeight)));
    }
    const int overflow = std::accumulate(widths.begin(), widths.end(), 0) - available;
    const auto widestIt = std::max_element(widths.begin(), widths.end());
    const int widest = int(widestIt - widths.begin());
    if (overflow > 0) {
        widths[widest] = std::max(minWidth, widths[widest] - overflow);
    } else if (overflow < 0) {
        widths[widest] += -overflow;
    }

    for (int index = 0; index < count; ++index) {
        table->setColumnWidth(index, widths.at(index));
    }
}

}  // namespace weld