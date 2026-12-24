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

constexpr int kCellPadding = 18;

}

QVector<double> estimateColumnWeights(const QTableWidget* table, int count) {
    QVector<double> weights;
    weights.reserve(count);
    for (int i = 0; i < count; ++i) {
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

    const int available =
        std::max(table->viewport()->width() - margin, count * minWidth);
    double totalWeight = std::accumulate(effective.begin(), effective.end(), 0.0);
    if (totalWeight == 0.0) totalWeight = 1.0;

    QHeaderView* header = table->horizontalHeader();
    header->setSectionResizeMode(QHeaderView::Fixed);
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

    const int available =
        std::max(table->viewport()->width() - margin, count * minWidth);
    const int total = std::accumulate(content.begin(), content.end(), 0);

    QVector<int> widths = content;
    if (total < available) {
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

}
