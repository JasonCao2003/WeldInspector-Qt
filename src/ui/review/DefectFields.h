#pragma once

#include <QString>
#include <QVariantMap>

#include <optional>

#include "db/repository.h"

namespace weld {

// 行 -> result_id / defect_id
qint64 defectId(const QVariantMap& defect);

// 外键列（image_id / class_id）-> 可空整数
std::optional<qint64> optIdField(const QVariantMap& row, const char* key);

// 可空整数 / 可空布尔
std::optional<int> optIntField(const QVariantMap& row, const char* key);
std::optional<bool> optBoolField(const QVariantMap& row, const char* key);

// 缺陷类别名
QString defectClassName(const QVariantMap& defect);

// 是否已删除（软删）
bool defectDeleted(const QVariantMap& defect);

// 缺陷框（原图像素）
inline DefectBox defectBox(const QVariantMap& defect) {
    DefectBox box;
    box.xMin = defect.value(QStringLiteral("x_min")).toDouble();
    box.yMin = defect.value(QStringLiteral("y_min")).toDouble();
    box.xMax = defect.value(QStringLiteral("x_max")).toDouble();
    box.yMax = defect.value(QStringLiteral("y_max")).toDouble();
    return box;
}

// 「未定级」下拉项的数据（无数据）
inline QVariant noSeverityData() { return QVariant(); }

// 三态下拉（超标）的「未定级」项数据（无数据）
inline QVariant noOverLimitData() { return QVariant(); }

}