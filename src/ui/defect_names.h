#pragma once

#include <QHash>
#include <QString>

namespace weld {

// 模型类别名 → 中文显示名；未命中返回原名
inline QString defectDisplayName(const QString& modelName) {
    static const QHash<QString, QString> kMap = {
        {QStringLiteral("crack"), QStringLiteral("裂纹")},
        {QStringLiteral("porosity"), QStringLiteral("气孔")},
        {QStringLiteral("lack_of_fusion"), QStringLiteral("未熔合")},
        {QStringLiteral("lack_of_penetration"), QStringLiteral("未焊透")},
        {QStringLiteral("incomplete_penetration"), QStringLiteral("未焊透")},
        {QStringLiteral("slag_inclusion"), QStringLiteral("夹渣")},
        {QStringLiteral("tungsten_inclusion"), QStringLiteral("夹钨")},
        {QStringLiteral("undercut"), QStringLiteral("咬边")},
        {QStringLiteral("burn_through"), QStringLiteral("烧穿")},
        {QStringLiteral("concavity"), QStringLiteral("凹陷")},
        {QStringLiteral("overlap"), QStringLiteral("焊瘤")},
        {QStringLiteral("excess_penetration"), QStringLiteral("焊瘤")},
        {QStringLiteral("inclusion"), QStringLiteral("夹杂")},
        {QStringLiteral("circle_defect"), QStringLiteral("圆形缺陷")},
        {QStringLiteral("circular_defect"), QStringLiteral("圆形缺陷")},
        {QStringLiteral("linear_defect"), QStringLiteral("线性缺陷")},
    };

    QString key = modelName.trimmed().toLower();
    key.replace(QLatin1Char(' '), QLatin1Char('_'));
    key.replace(QLatin1Char('-'), QLatin1Char('_'));
    return kMap.value(key, modelName);
}

}
