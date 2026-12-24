#include "ui/review/DefectFields.h"

namespace weld {

// 读取缺陷行的 result_id，空值或非数字时返回 0（没有 id）
qint64 defectId(const QVariantMap& defect) {
    const QVariant value = defect.value(QStringLiteral("result_id"));
    if (!value.isValid() || value.isNull() || value.toString().isEmpty()) return 0;
    bool ok = false;
    const qint64 number = value.toLongLong(&ok);
    return ok ? number : 0;
}

// 读取外键列（image_id / class_id）的可空整数，空值返回 nullopt
std::optional<qint64> optIdField(const QVariantMap& row, const char* key) {
    const QVariant value = row.value(QString::fromLatin1(key));
    if (!value.isValid() || value.isNull() || value.toString().isEmpty())
        return std::nullopt;
    bool ok = false;
    const qint64 number = value.toLongLong(&ok);
    return ok ? std::optional<qint64>(number) : std::nullopt;
}

// 读取可整数字段，空值返回 nullopt（绝不拿 0 顶替 NULL）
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

}