// 评定规则与尺寸换算 —— 对应 Python 版 weldinspector/core/rules.py。
//
// 链路：evaluation_settings（选一份）→ evaluation_rule（该设置下的判据）
//      → 对每个缺陷算 length_mm/area_mm2 → 逐条比对 → 定级 + 超标。
//
// 换算口径（与服务端 ReviewService.applyRealSize 一致）：
//     width_mm  = (x_max - x_min) * pixel_size_mm
//     height_mm = (y_max - y_min) * pixel_size_mm
//     area_mm2  = width_mm * height_mm
//     length_mm = max(width_px, height_px) * pixel_size_mm   // 长边，非轮廓长度
//
// ⚠️ 未标定（pixel_size_mm 为空）时 mm 值一律留 null，下游 UI 显示
//    「需先做像质计标定」，**不能拿 0 糊过去**。
#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <optional>
#include <vector>

namespace weld {

// -- 缺陷形状 ---------------------------------------------------------------
inline constexpr const char* kShapePoint = "POINT";
inline constexpr const char* kShapeLine = "LINE";
inline constexpr const char* kShapeArea = "AREA";

QString shapeLabel(const QString& shape);

// -- 判据指标 ---------------------------------------------------------------
inline constexpr const char* kMetricLength = "length";
inline constexpr const char* kMetricArea = "area";
inline constexpr const char* kMetricHeight = "height";
inline constexpr const char* kMetricWidth = "width";
inline constexpr const char* kMetricCount = "count";

QString metricLabel(const QString& metric);
QStringList allMetrics();

// -- 质量等级 ---------------------------------------------------------------
// ⚠️ **必须是 QString**：早先是 `const char*` + `QLatin1String(...)`，
//    UTF-8 字节被当 Latin-1 解码，评定结论下拉框里全是乱码。
//    中文常量一律 QStringLiteral —— 这是本仓库的硬约定。
inline const QString kGradePass = QStringLiteral("合格");
inline const QString kGradeRepair = QStringLiteral("返修");
inline const QString kGradeScrap = QStringLiteral("报废");
inline const QString kGradePending = QStringLiteral("待定");

QStringList allGrades();

/// 一个缺陷的换算结果。mm 字段在未标定时为空。
struct DefectMetrics {
    double widthPx = 0.0;
    double heightPx = 0.0;
    double areaPx2 = 0.0;
    std::optional<double> widthMm;
    std::optional<double> heightMm;
    std::optional<double> areaMm2;
    std::optional<double> lengthMm;

    bool calibrated() const { return lengthMm.has_value(); }
};

/// 把像素框换算成实际尺寸。pixelSizeMm 为空表示未标定。
///
/// lengthMm 取**长边**，与服务端一致 —— 它不是轮廓的真实长度。
DefectMetrics computeMetrics(double xMin, double yMin, double xMax, double yMax,
                              std::optional<double> pixelSizeMm);

/// 一条判据行（来自 evaluation_rule 表）。
struct Rule {
    qint64 ruleId = 0;
    qint64 settingsId = 0;
    /// 空表示适用于全部类别。
    std::optional<qint64> classId;
    QString metric;
    QString op;
    double threshold = 0.0;
    std::optional<int> severityLevel;
    bool isOverLimit = false;
    QString remark;
};

/// 一条判据的命中结果。
struct RuleHit {
    qint64 ruleId = 0;
    QString metric;
    QString op;
    double threshold = 0.0;
    /// 未标定时为空。
    std::optional<double> actual;
    bool matched = false;
    std::optional<int> severityLevel;
    /// 三态：命中才有值。
    std::optional<bool> isOverLimit;
    QString remark;
};

/// 一个缺陷的最终判定。
struct Judgement {
    /// 无任何规则命中时为空（**未定级**，不是默认「合格」）。
    std::optional<int> severityLevel;
    std::optional<bool> isOverLimit;
    std::vector<RuleHit> hits;

    bool overLimit() const { return isOverLimit.value_or(false); }
};

/// 按规则集给缺陷定级。
///
/// 多条命中时严重度取**最高**（数字最小，1 最严重），is_over_limit 取**或**。
Judgement evaluateDefect(const DefectMetrics& metrics, const std::vector<Rule>& rules,
                         std::optional<qint64> classId = {}, int count = 1);

/// 按整图缺陷汇总给一个质量等级建议（保守默认，可在设置页调整）。
///
///  * 有任何超标 → 返修
///  * 无超标但存在 1 级 → 返修
///  * 无超标、存在 2 级 → 待定
///  * 其余 → 合格
QString suggestGrade(const std::vector<Judgement>& judgements);

/// 比较符判定：> >= < <= = ==，未知比较符一律 false。
bool compareValue(double actual, const QString& op, double threshold);

/// 解析 evaluation_settings.acceptance_criteria（JSON 字符串）。
/// 解析失败返回空对象 —— 该字段是自由文本，不能让它把设置页搞崩。
QJsonObject parseAcceptanceCriteria(const QString& raw);

}  // namespace weld