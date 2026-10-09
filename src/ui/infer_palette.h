// 按类别取画框颜色。
//
// 对应 Python 版 weldinspector/ui/infer_palette.py。
// 颜色按 label_id 轮转（和 Web 端 DEFECT_COLORS 同一套色），而不是按类别名
// —— 这样后端加类别时不用补色板。
//
// ⚠️ Python 版用鸭子类型 `_get(entity, key)`（dict 就 .get，别的就 getattr）。
//    C++ 端没有这个自由度，这里把字段显式列出来：classId / className /
//    overLimit。SQL NULL 用 std::optional 表达 —— 这个三态是**语义**差异，
//    不是偷懒：「未定级」(null) 和「合格」(0) 在界面上必须是两种颜色。
#pragma once

#include <QString>
#include <QStringList>

#include <optional>

namespace weld {

/// 与 Web 端 src/utils/defect.js 的 DEFECT_COLORS 一致。
/// 返回函数局部 static 的引用（避免全局静态的初始化顺序问题）。
const QStringList& defectColors();

/// 未定级 / 超标 的语义色。
inline constexpr const char* kColorOverLimit = "#f56c6c";
inline constexpr const char* kColorPass = "#67c23a";
inline constexpr const char* kColorUnknown = "#909399";

/// 按缺陷的 class_id 取颜色。
///
/// 优先用 classId（1-based，与 defect_class 主键一致）；缺失或为 0 时
/// 退回按名称的稳定哈希，保证同一类别每次颜色相同。
QString colorForLabel(std::optional<qint64> classId, const QString& className);

/// 三态 is_over_limit 的语义色。nullopt 是「未定级」，不是「合格」。
QString colorForStatus(std::optional<bool> overLimit);

}  // namespace weld