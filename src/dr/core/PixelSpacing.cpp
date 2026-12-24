#include "dr/core/PixelSpacing.h"

#include <QCoreApplication>
#include <QStringList>

namespace weld::dr {
namespace {

constexpr double kCmillimetersToMillimeters = 10.0;

}

PixelSpacing::PixelSpacing(double x, double y, const QString& unit, Source source)
    : x_(x), y_(y), unit_(unit), source_(source) {}

double PixelSpacing::toMillimeters(double value) const {
    if (unit_ == QStringLiteral("cm")) return value * kCmillimetersToMillimeters;
    return value;
}

bool PixelSpacing::isValid() const {
    const bool unitOk = unit_ == QStringLiteral("mm") || unit_ == QStringLiteral("cm");
    return unitOk && xMillimeters() > 0.0 && yMillimeters() > 0.0;
}

void PixelSpacing::setManual(double x, double y, const QString& unit) {
    set(x, y, unit, Source::kManual);
}

void PixelSpacing::set(double x, double y, const QString& unit, Source source) {
    x_ = x;
    y_ = y;
    unit_ = unit.isEmpty() ? QStringLiteral("mm") : unit;
    source_ = source;
}

PixelSpacing PixelSpacing::fromDicomString(const QString& text) {
    QString trimmed = text.trimmed();
    trimmed.replace(QStringLiteral(" / "), QStringLiteral("\\"));
    if (trimmed.isEmpty()) return {};

    bool ok = false;
    const double first = trimmed.split(QLatin1Char('\\')).first().trimmed().toDouble(&ok);
    if (!ok || first <= 0.0) return {};

    const QStringList parts = trimmed.split(QLatin1Char('\\'));
    double second = first;
    if (parts.size() >= 2) {
        bool secondOk = false;
        const double candidate = parts.at(1).trimmed().toDouble(&secondOk);
        if (secondOk && candidate > 0.0) second = candidate;
    }
    return PixelSpacing(first, second, QStringLiteral("mm"), Source::kDicomTag);
}

PixelSpacing PixelSpacing::fallbackDefault() {
    return PixelSpacing(kFallbackMillimeters, kFallbackMillimeters, QStringLiteral("mm"),
                        Source::kFallback);
}

QString PixelSpacing::toDicomString(int decimals) const {
    return QStringLiteral("%1\\%2")
        .arg(QString::number(x_, 'f', decimals), QString::number(y_, 'f', decimals));
}

QString PixelSpacing::toDisplayString(int decimals) const {
    return QStringLiteral("%1 %2/px × %3 %4/px")
        .arg(QString::number(xMillimeters(), 'f', decimals), unit_,
             QString::number(yMillimeters(), 'f', decimals), unit_);
}

bool PixelSpacing::operator==(const PixelSpacing& other) const {
    return x_ == other.x_ && y_ == other.y_ && unit_ == other.unit_ &&
           source_ == other.source_;
}

QString pixelSpacingSourceName(PixelSpacing::Source source) {
    switch (source) {
        case PixelSpacing::Source::kProjectFile:
            return QStringLiteral("项目文件");
        case PixelSpacing::Source::kDicomTag:
            return QStringLiteral("DICOM 标签");
        case PixelSpacing::Source::kManual:
            return QStringLiteral("手动校正");
        case PixelSpacing::Source::kFallback:
            return QStringLiteral("默认值（%1 mm/px，设备缺省）")
                .arg(PixelSpacing::kFallbackMillimeters, 0, 'f', 4);
        case PixelSpacing::Source::kDefault:
            break;
    }
    return QStringLiteral("默认值（未标定）");
}

}