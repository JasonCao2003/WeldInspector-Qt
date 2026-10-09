#include "core/rules.h"

#include <QJsonDocument>
#include <QJsonValue>

#include <algorithm>
#include <cmath>

namespace weld {
namespace {

/// 四舍五入到 n 位小数（与 Python round(x, n) 的语义一致）。
double roundTo(double value, int digits) {
    const double factor = std::pow(10.0, digits);
    return std::round(value * factor) / factor;
}

std::optional<double> metricValue(const QString& metric, const DefectMetrics& metrics,
                                  int count) {
    if (metric == QLatin1String(kMetricLength)) return metrics.lengthMm;
    if (metric == QLatin1String(kMetricArea)) return metrics.areaMm2;
    if (metric == QLatin1String(kMetricHeight)) return metrics.heightMm;
    if (metric == QLatin1String(kMetricWidth)) return metrics.widthMm;
    if (metric == QLatin1String(kMetricCount)) return double(count);
    return std::nullopt;
}

}  // namespace

QString shapeLabel(const QString& shape) {
    if (shape == QLatin1String(kShapePoint)) return QStringLiteral("点状");
    if (shape == QLatin1String(kShapeLine)) return QStringLiteral("线状");
    if (shape == QLatin1String(kShapeArea)) return QStringLiteral("面积状");
    return shape;
}

QString metricLabel(const QString& metric) {
    if (metric == QLatin1String(kMetricLength)) return QStringLiteral("长度(mm)");
    if (metric == QLatin1String(kMetricArea)) return QStringLiteral("面积(mm²)");
    if (metric == QLatin1String(kMetricHeight)) return QStringLiteral("高度(mm)");
    if (metric == QLatin1String(kMetricWidth)) return QStringLiteral("宽度(mm)");
    if (metric == QLatin1String(kMetricCount)) return QStringLiteral("数量(个)");
    return metric;
}

QStringList allMetrics() {
    return {QLatin1String(kMetricLength), QLatin1String(kMetricArea),
            QLatin1String(kMetricHeight), QLatin1String(kMetricWidth),
            QLatin1String(kMetricCount)};
}

QStringList allGrades() {
    return {kGradePass, kGradeRepair,
            kGradeScrap, kGradePending};
}

DefectMetrics computeMetrics(double xMin, double yMin, double xMax, double yMax,
                              std::optional<double> pixelSizeMm) {
    DefectMetrics metrics;
    metrics.widthPx = std::max(0.0, xMax - xMin);
    metrics.heightPx = std::max(0.0, yMax - yMin);
    metrics.areaPx2 = metrics.widthPx * metrics.heightPx;

    // ⚠️ 未标定时一律留 null，**严禁用 0** —— 0 会被判据当成「超标」或
    // 「合格」，而真实含义是「未知」。
    if (!pixelSizeMm.has_value() || *pixelSizeMm <= 0.0) return metrics;

    const double widthMm = metrics.widthPx * *pixelSizeMm;
    const double heightMm = metrics.heightPx * *pixelSizeMm;
    metrics.widthMm = roundTo(widthMm, 3);
    metrics.heightMm = roundTo(heightMm, 3);
    metrics.areaMm2 = roundTo(widthMm * heightMm, 3);
    metrics.lengthMm = roundTo(std::max(metrics.widthPx, metrics.heightPx) * *pixelSizeMm, 3);
    return metrics;
}

bool compareValue(double actual, const QString& op, double threshold) {
    if (op == QStringLiteral(">")) return actual > threshold;
    if (op == QStringLiteral(">=")) return actual >= threshold;
    if (op == QStringLiteral("<")) return actual < threshold;
    if (op == QStringLiteral("<=")) return actual <= threshold;
    if (op == QStringLiteral("=") || op == QStringLiteral("=="))
        return std::fabs(actual - threshold) < 1e-9;
    return false;
}

Judgement evaluateDefect(const DefectMetrics& metrics, const std::vector<Rule>& rules,
                         std::optional<qint64> classId, int count) {
    Judgement result;
    result.hits.reserve(rules.size());

    for (const Rule& rule : rules) {
        // 规则针对别的类别就跳过；classId 为空的规则适用于全部。
        if (rule.classId.has_value() && classId.has_value() && *rule.classId != *classId)
            continue;

        const std::optional<double> actual = metricValue(rule.metric, metrics, count);
        RuleHit hit;
        hit.ruleId = rule.ruleId;
        hit.metric = rule.metric;
        hit.op = rule.op;
        hit.threshold = rule.threshold;
        hit.severityLevel = rule.severityLevel;
        hit.remark = rule.remark;

        if (!actual.has_value()) {
            // 未标定却要判 mm 类指标 —— 记一条未命中，并提示需要标定。
            hit.matched = false;
            hit.remark = QStringLiteral("需先做像质计标定");
            result.hits.push_back(hit);
            continue;
        }

        hit.actual = actual;
        hit.matched = compareValue(*actual, rule.op, rule.threshold);
        if (hit.matched) hit.isOverLimit = rule.isOverLimit;
        result.hits.push_back(hit);
    }

    std::vector<RuleHit> matched;
    for (const RuleHit& hit : result.hits)
        if (hit.matched) matched.push_back(hit);

    if (matched.empty()) {
        // 没有命中 ⇒ 未定级（两个字段都空），而不是默认「合格」。
        return result;
    }

    bool anyLevel = false;
    int best = 0;
    for (const RuleHit& hit : matched) {
        if (!hit.severityLevel.has_value()) continue;
        if (!anyLevel || *hit.severityLevel < best) {
            best = *hit.severityLevel;
            anyLevel = true;
        }
    }
    if (anyLevel) result.severityLevel = best;

    bool over = false;
    for (const RuleHit& hit : matched)
        if (hit.isOverLimit.value_or(false)) over = true;
    result.isOverLimit = over;

    return result;
}

QString suggestGrade(const std::vector<Judgement>& judgements) {
    if (judgements.empty()) return kGradePass;

    for (const Judgement& judgement : judgements) {
        if (judgement.isOverLimit.value_or(false)) return kGradeRepair;
    }

    bool anyLevel = false;
    int best = 0;
    for (const Judgement& judgement : judgements) {
        if (!judgement.severityLevel.has_value()) continue;
        if (!anyLevel || *judgement.severityLevel < best) {
            best = *judgement.severityLevel;
            anyLevel = true;
        }
    }
    // 一个都没定级 ⇒ 无从判断，待定。
    if (!anyLevel) return kGradePending;
    if (best <= 1) return kGradeRepair;
    if (best == 2) return kGradePending;
    return kGradePass;
}

QJsonObject parseAcceptanceCriteria(const QString& raw) {
    if (raw.trimmed().isEmpty()) return {};
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError) return {};
    if (!doc.isObject()) return {};
    return doc.object();
}

}  // namespace weld