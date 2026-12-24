#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <optional>
#include <vector>

namespace weld {

inline constexpr const char* kShapePoint = "POINT";
inline constexpr const char* kShapeLine = "LINE";
inline constexpr const char* kShapeArea = "AREA";

QString shapeLabel(const QString& shape);

inline constexpr const char* kMetricLength = "length";
inline constexpr const char* kMetricArea = "area";
inline constexpr const char* kMetricHeight = "height";
inline constexpr const char* kMetricWidth = "width";
inline constexpr const char* kMetricCount = "count";

QString metricLabel(const QString& metric);
QStringList allMetrics();

inline const QString kGradePass = QStringLiteral("合格");
inline const QString kGradeRepair = QStringLiteral("返修");
inline const QString kGradeScrap = QStringLiteral("报废");
inline const QString kGradePending = QStringLiteral("待定");

QStringList allGrades();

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

// 把像素框换算成实际尺寸
DefectMetrics computeMetrics(double xMin, double yMin, double xMax, double yMax,
                              std::optional<double> pixelSizeMm);

struct Rule {
    qint64 ruleId = 0;
    qint64 settingsId = 0;
    std::optional<qint64> classId;
    QString metric;
    QString op;
    double threshold = 0.0;
    std::optional<int> severityLevel;
    bool isOverLimit = false;
    QString remark;
};

struct RuleHit {
    qint64 ruleId = 0;
    QString metric;
    QString op;
    double threshold = 0.0;
    std::optional<double> actual;
    bool matched = false;
    std::optional<int> severityLevel;
    std::optional<bool> isOverLimit;
    QString remark;
};

struct Judgement {
    std::optional<int> severityLevel;
    std::optional<bool> isOverLimit;
    std::vector<RuleHit> hits;

    bool overLimit() const { return isOverLimit.value_or(false); }
};

// 按规则集给缺陷定级
Judgement evaluateDefect(const DefectMetrics& metrics, const std::vector<Rule>& rules,
                         std::optional<qint64> classId = {}, int count = 1);

// 按整图缺陷汇总给一个质量等级建议（保守默认，可在设置页调整）
QString suggestGrade(const std::vector<Judgement>& judgements);

// 比较符判定：> >= < <= = ==，未知比较符一律 false
bool compareValue(double actual, const QString& op, double threshold);

// 解析 evaluation_settings.acceptance_criteria（JSON 字符串）
QJsonObject parseAcceptanceCriteria(const QString& raw);

}