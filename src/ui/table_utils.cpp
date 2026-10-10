#include "ui/table_utils.h"

#include <QFontMetrics>
#include <QHeaderView>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QWidget>

#include <algorithm>
#include <numeric>

namespace weld {
namespace {

QString headerText(const QTableWidget* table, int index) {
    const QTableWidgetItem* item = table->horizontalHeaderItem(index);
    return item ? item->text() : QStringLiteral("列");
}

/// 单元格文字两侧的内边距 + 网格线（经验值）。
constexpr int kCellPadding = 18;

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

void fitColumnsToContent(QTableWidget* table, int minWidth, int margin) {
    if (table == nullptr) return;
    const int count = table->columnCount();
    if (count == 0) return;

    // 1) 每列的**内容宽度** = max(表头, 单元格文字, 单元格控件 sizeHint)。
    //    ⚠️ 必须带上 cellWidget：快捷键表的第二列是 QKeySequenceEdit，
    //    没有 item、只有控件；只看文字会把它压到只剩表头那么宽。
    QVector<int> content(count, 0);
    const QFontMetrics headerMetrics(table->horizontalHeader()->font());
    for (int column = 0; column < count; ++column) {
        content[column] =
            headerMetrics.horizontalAdvance(headerText(table, column));
    }
    for (int row = 0; row < table->rowCount(); ++row) {
        for (int column = 0; column < count; ++column) {
            if (QWidget* editor = table->cellWidget(row, column)) {
                content[column] = std::max(content[column], editor->sizeHint().width());
                continue;
            }
            const QTableWidgetItem* item = table->item(row, column);
            if (item == nullptr) continue;
            const QFontMetrics metrics(item->font());
            content[column] = std::max(content[column], metrics.horizontalAdvance(item->text()));
        }
    }
    for (int column = 0; column < count; ++column) {
        content[column] = std::max(minWidth, content[column] + kCellPadding);
    }

    // 2) 目标总宽 = 视口宽 - 余量，且不低于「每列 minWidth」。
    const int available =
        std::max(table->viewport()->width() - margin, count * minWidth);
    const int total = std::accumulate(content.begin(), content.end(), 0);

    QVector<int> widths = content;
    if (total < available) {
        // 内容没占满 → 富余按内容比例摊平（最后一列吸收取整误差）。
        const int extra = available - total;
        int assigned = 0;
        for (int column = 0; column < count; ++column) {
            const int add = (column == count - 1)
                                ? extra - assigned
                                : int(qint64(extra) * content[column] / total);
            widths[column] += add;
            assigned += add;
        }
    } else if (total > available) {
        // 内容超出 → 按比例压缩，但不低于 minWidth；压不下就横向滚动。
        for (int column = 0; column < count; ++column) {
            const int scaled = int(qint64(available) * content[column] / total);
            widths[column] = std::max(minWidth, scaled);
        }
    }

    QHeaderView* header = table->horizontalHeader();
    header->setSectionResizeMode(QHeaderView::Interactive);
    for (int column = 0; column < count; ++column) {
        table->setColumnWidth(column, widths.at(column));
    }
}

}  // namespace weld
