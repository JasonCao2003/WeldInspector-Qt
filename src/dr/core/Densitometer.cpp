#include "dr/core/Densitometer.h"

#include <QCoreApplication>
#include <QString>
#include <QStringList>

#include <cmath>

namespace weld::dr {

void Densitometer::calibrateFromImage(const ImageData& image) {
    // ⚠️ 全黑影像（maxValue == 0）时**不能**把基准设成 0：那会让
    //    log10(0 / v) = -inf，所有读数都变成 NaN，界面只能显示「—」。
    //    此时正确做法是「没有基准」，让 UI 明说，而不是给一个假基准。
    if (image.isNull() || !(image.maxValue() > 0)) {
        referenceGray_ = 0.0;
        calibrated_ = false;
        referenceSource_ = ReferenceSource::kNone;
        return;
    }
    referenceGray_ = double(image.maxValue());
    // 刻意置 true：这个降级基准能算出**相对黑度**，Prompt §5.2 明确要这个。
    // 「能不能跨图比」由 referenceSource_ 表达 —— 早先这里置 false，
    // measure() 一律返回 NaN，等于把整个降级策略写死成不可用：
    // 界面上黑度永远显示「—」，而用户以为是自己操作错了。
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
    // I = 0 时 log10 无穷大；物理上那已经是「不透光」，直接拒绝而不是给个 inf。
    if (!(value > 0.0)) return kInvalid;
    const double density = std::log10(referenceGray_ / value);
    if (!std::isfinite(density)) return kInvalid;
    return density;
}

Densitometer::Statistics Densitometer::measureRegion(const ImageData& image,
                                                      const QRect& region) const {
    Statistics statistics;
    if (image.isNull() || !calibrated_) return statistics;

    // 区域裁到影像内。负边界的 QRect 在 Qt 里 width()/height() 仍为正，
    // 必须先与 image.rect() 求交再判空，否则会读到越界像素。
    const QRect clipped = region.intersected(image.rect());
    if (clipped.isEmpty()) return statistics;

    // D = log10(I0/I) 是非线性函数，所以统计量要在**黑度域**上算：
    // 先逐点求 D，再求 mean/max/min/stddev。直接在灰度域求均值再取 log
    // 得到的是 log(I0/mean(I))，与逐点平均差得很远（Jensen 不等式）。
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
            if (!(value > 0.0)) continue;  ///< 全黑像素对 log 无意义，跳过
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
    // 样本方差（n-1）。n == 1 时标准差定义为 0。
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
        return QCoreApplication::translate("dr", "黑度：无有效读数");
    }
    return QCoreApplication::translate("dr", "黑度 均值 %1 最大 %2 最小 %3 标准差 %4（%5 像素）")
        .arg(QString::number(statistics.mean, 'f', 2),
             QString::number(statistics.maximum, 'f', 2),
             QString::number(statistics.minimum, 'f', 2),
             QString::number(statistics.standardDeviation, 'f', 2))
        .arg(statistics.count);
}

}  // namespace weld::dr