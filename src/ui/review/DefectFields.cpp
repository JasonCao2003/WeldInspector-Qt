#include "ui/review/DefectFields.h"

namespace weld {

qint64 defectId(const QVariantMap& defect) {
    const QVariant value = defect.value(QStringLiteral("result_id"));
    if (!value.isValid() || value.isNull() || value.toString().isEmpty()) return 0;
    bool ok = false;
    const qint64 number = value.toLongLong(&ok);
    return ok ? number : 0;
}

std::optional<qint64> optIdField(const QVariantMap& row, const char* key) {
    const QVariant value = row.value(QString::fromLatin1(key));
    if (!value.isValid() || value.isNull() || value.toString().isEmpty())
        return std::nullopt;
    bool ok = false;
    const qint64 number = value.toLongLong(&ok);
    return ok ? std::optional<qint64>(number) : std::nullopt;
}

std::optional<int> optIntField(const QVariantMap& row, const char* key) {
    const QVariant value = row.value(QString::fromLatin1(key));
    if (!value.isValid() || value.isNull() || value.toString().isEmpty())
        return std::nullopt;
    bool ok = false;
    const int number = value.toInt(&ok);
    return ok ? std::optional<int>(number) : std::nullopt;
}

std::optional<bool> optBoolField(const QVariantMap& row, const char* key) {
    const QVariant value = row.value(QString::fromLatin1(key));
    if (!value.isValid() || value.isNull() || value.toString().isEmpty())
        return std::nullopt;
    return std::optional<bool>(value.toBool());
}

QString defectClassName(const QVariantMap& defect) {
    return defect.value(QStringLiteral("class_name")).toString();
}

bool defectDeleted(const QVariantMap& defect) {
    return defect.value(QStringLiteral("status")).toString() ==
           QLatin1String(DEFECT_DELETED);
}

}  // namespace weld