#include "dr/core/PixelSpacing.h"

#include <QCoreApplication>
#include <QStringList>

namespace weld::dr {
namespace {

/// cm → mm 的换算因子。
constexpr double kCmillimetersToMillimeters = 10.0;

}  // namespace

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
    // DICOM 的 PixelSpacing 是反斜杠分隔的 **反向斜杠字符串**（不是 JSON），
    // 形如 "0.2\0.2"。多值时只取第一个（见头文件说明）。
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) return {};

    bool ok = false;
    const double first = trimmed.split(QLatin1Char('\\')).first().trimmed().toDouble(&ok);
    if (!ok || first <= 0.0) return {};

    // 第二个值能解析且与第一个不同 —— 说明是非等比采样，原样保留。
    const QStringList parts = trimmed.split(QLatin1Char('\\'));
    double second = first;
    if (parts.size() >= 2) {
        bool secondOk = false;
        const double candidate = parts.at(1).trimmed().toDouble(&secondOk);
        if (secondOk && candidate > 0.0) second = candidate;
    }
    return PixelSpacing(first, second, QStringLiteral("mm"), Source::kDicomTag);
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
            return QCoreApplication::translate("dr", "项目文件");
        case PixelSpacing::Source::kDicomTag:
            return QCoreApplication::translate("dr", "DICOM 标签");
        case PixelSpacing::Source::kManual:
            return QCoreApplication::translate("dr", "手动校正");
        case PixelSpacing::Source::kDefault:
            break;
    }
    return QCoreApplication::translate("dr", "默认值（未标定）");
}

}  // namespace weld::dr