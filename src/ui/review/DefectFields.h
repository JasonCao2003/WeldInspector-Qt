// 缺陷行的字段读取helper。
//
// 抽出来的原因：这些函数在 review_page.cpp / detection_page.cpp 里各有一份
// 拷贝，且**三态语义**（SQL NULL vs 空串 vs 有值）必须处处一致 ——
// 「未定级」和「合格」在界面上必须是两种东西，任何一处把 NULL 顶替成 0
// 或 false，审计记录就会失真。
#pragma once

#include <QString>
#include <QVariantMap>

#include <optional>

#include "db/repository.h"

namespace weld {

/// 行 -> result_id / defect_id。SQL NULL 与空串都还原成 0（「没有 id」）。
qint64 defectId(const QVariantMap& defect);

/// 外键列（image_id / class_id）-> 可空整数。
std::optional<qint64> optIdField(const QVariantMap& row, const char* key);

/// 可空整数 / 可空布尔。**绝不**用 0 / false 顶替 NULL。
std::optional<int> optIntField(const QVariantMap& row, const char* key);
std::optional<bool> optBoolField(const QVariantMap& row, const char* key);

/// 缺陷类别名。
QString defectClassName(const QVariantMap& defect);

/// 是否已删除（软删）。
bool defectDeleted(const QVariantMap& defect);

/// 缺陷框（原图像素）。
///
/// ⚠️ 返回的是**数据层坐标**，与视图的旋转 / 镜像无关。
inline DefectBox defectBox(const QVariantMap& defect) {
    DefectBox box;
    box.xMin = defect.value(QStringLiteral("x_min")).toDouble();
    box.yMin = defect.value(QStringLiteral("y_min")).toDouble();
    box.xMax = defect.value(QStringLiteral("x_max")).toDouble();
    box.yMax = defect.value(QStringLiteral("y_max")).toDouble();
    return box;
}

/// 「未定级」下拉项的数据（无数据）。
inline QVariant noSeverityData() { return QVariant(); }

/// 三态下拉（超标）的「未定级」项数据（无数据）。
inline QVariant noOverLimitData() { return QVariant(); }

}  // namespace weld