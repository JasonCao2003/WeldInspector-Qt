#pragma once

#include <QString>
#include <QStringList>

#include <optional>

namespace weld {

// 与 Web 端 src/utils/defect.js 的 DEFECT_COLORS 一致
const QStringList& defectColors();

inline constexpr const char* kColorOverLimit = "#f56c6c";
inline constexpr const char* kColorPass = "#67c23a";
inline constexpr const char* kColorUnknown = "#909399";

// 按缺陷的 class_id 取颜色
QString colorForLabel(std::optional<qint64> classId, const QString& className);

// 三态 is_over_limit 的语义色
QString colorForStatus(std::optional<bool> overLimit);

}