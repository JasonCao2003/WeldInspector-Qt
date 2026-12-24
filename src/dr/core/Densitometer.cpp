#include "dr/core/Densitometer.h"

#include <QCoreApplication>
#include <QString>
#include <QStringList>

#include <cmath>

namespace weld::dr {

void Densitometer::calibrateFromImage(const ImageData& image) {
    if (image.isNull() || !(image.maxValue() > 0)) {
        referenceGray_ = 0.0;
        calibrated_ = false;
        referenceSource_ = ReferenceSource::kNone;
        return;
    }
    referenceGray_ = double(image.maxValue());
    calibrated_ = true;
    referenceSource_ = ReferenceSource::kImageMax;
}

void Densitometer::setReferenceGray(double grayLevel) {
    if (!(grayLevel > 0.0) || !std::isfinite(grayLevel)) {
        referenceGray_ = 0.0;
        calibrated_ = false;
        referenceSource_ = ReferenceSource::kNone;
        return;
    }
    referenceGray_ = grayLevel;
    calibrated_ = true;
    referenceSource_ = ReferenceSource::kPunched;
}

double Densitometer::measure(quint16 raw) const {
    if (!calibrated_) return kInvalid;
    const double value = double(raw);
    if (!(value > 0.0)) return kInvalid;
    const double density = std::log10(referenceGray_ / value);
    if (!std::isfinite(density)) return kInvalid;
    return density;
}

Densitometer::Statistics Densitometer::measureRegion(const ImageData& image,
                                                      const QRect& region) const {
    Statistics statistics;
    if (image.isNull() || !calibrated_) return statistics;

    const QRect clipped = region.intersected(image.rect());
    if (clipped.isEmpty()) return statistics;

    double sum = 0.0;
    double sumSquares = 0.0;
    double maximum = -std::numeric_limits<double>::infinity();
    double minimum = std::numeric_limits<double>::infinity();
    quint64 count = 0;

    for (int y = clipped.top(); y <= clipped.bottom(); ++y) {
        const quint16* line = image.scanLine(y);
        if (line == nullptr) continue;
        for (int x = clipped.left(); x <= clipped.right(); ++x) {
            const double value = double(line[x]);
            if (!(value > 0.0)) continue;
            const double density = std::log10(referenceGray_ / value);
            if (!std::isfinite(density)) continue;

            sum += density;
            sumSquares += density * density;
            maximum = std::max(maximum, density);
            minimum = std::min(minimum, density);
            ++count;
        }
    }

    if (count == 0) return statistics;

    statistics.count = count;
    statistics.mean = sum / double(count);
    const double variance =
        count > 1 ? (sumSquares - double(count) * statistics.mean * statistics.mean) /
                       double(count - 1)
                  : 0.0;
    statistics.standardDeviation = variance > 0.0 ? std::sqrt(variance) : 0.0;
    statistics.maximum = maximum;
    statistics.minimum = minimum;
    return statistics;
}

QString Densitometer::describe(const Statistics& statistics) {
    if (statistics.count == 0) {
        return QStringLiteral("黑度：无有效读数");
    }
    return QStringLiteral("黑度 均值 %1 最大 %2 最小 %3 标准差 %4（%5 像素）")
        .arg(QString::number(statistics.mean, 'f', 2),
             QString::number(statistics.maximum, 'f', 2),
             QString::number(statistics.minimum, 'f', 2),
             QString::number(statistics.standardDeviation, 'f', 2))
        .arg(statistics.count);
}

}