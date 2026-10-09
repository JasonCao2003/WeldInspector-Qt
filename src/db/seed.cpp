#include "db/seed.h"

#include "app/config.h"
#include "db/database.h"
#include "db/repository.h"

#include <iterator>

namespace weld {
namespace {

/// 行业标准种子（取自服务端 init.sql 里最常引用的几条）。
struct StandardSeed {
    const char* no;
    const char* name;
    const char* replace;
    const char* publisher;
};

constexpr StandardSeed kSeedStandards[] = {
    {"SY/T 4109-2020", "石油天然气钢质管道无损检测", "SY/T 4109-2013", "石油工业出版社"},
    {"GB/T 3323-2023", "焊缝无损检测 射线检测", nullptr, "中国标准出版社"},
    {"GB/T 15054-2017", "射线检测", nullptr, "中国标准出版社"},
    {"NB/T 47013-2015", "承压设备无损检测 第5部分：射线检测", nullptr, "石油工业出版社"},
};

struct SettingsSeed {
    const char* level;
    const char* exposureMethod;
    const char* material;
    const char* criteria;
};

constexpr SettingsSeed kSeedSettings[] = {
    {"Ⅰ级", "单壁单影", "碳钢", R"({"max_defect_length": 10, "max_defect_count": 3})"},
    {"Ⅱ级", "双壁单影", "碳钢、合金钢", R"({"max_defect_length": 20, "max_defect_count": 5})"},
    {"Ⅲ级", "双壁双影", "碳钢、合金钢、不锈钢", R"({"max_defect_length": 30, "max_defect_count": 8})"},
};

struct RuleSeed {
    const char* metric;
    const char* op;
    double threshold;
    int severity;
    bool overLimit;
};

/// 判据种子：I 级 = 短缺陷 10mm / 面积 60mm² 均判 4 级。
constexpr RuleSeed kSeedRules1[] = {
    {"length", ">", 10.0, 4, true},
    {"area", ">", 60.0, 4, true},
};
constexpr RuleSeed kSeedRules2[] = {
    {"length", ">", 20.0, 4, true},
    {"area", ">", 120.0, 3, true},
};
constexpr RuleSeed kSeedRules3[] = {
    {"length", ">", 30.0, 3, true},
    {"area", ">", 200.0, 2, true},
};

qint64 countRows(Database& db, const QString& table) {
    return db.scalar(QStringLiteral("SELECT COUNT(*) FROM %1").arg(table)).toLongLong();
}

}  // namespace

void seedIfEmpty(Database& db, Repository* repo) {
    seedSettings(db);
    seedStandards(db, repo);
    seedRules(db, repo);
    seedAppSettings(db);
}

void seedStandards(Database& db, Repository* repo) {
    if (countRows(db, QStringLiteral("industry_standard")) > 0) return;
    if (repo != nullptr) {
        for (const StandardSeed& seed : kSeedStandards) {
            repo->upsertStandard(
                QVariantMap{{QStringLiteral("standard_no"), QString::fromUtf8(seed.no)},
                            {QStringLiteral("standard_name"), QString::fromUtf8(seed.name)},
                            {QStringLiteral("replace_standard_no"),
                             seed.replace ? QString::fromUtf8(seed.replace) : QString()},
                            {QStringLiteral("publisher"), QString::fromUtf8(seed.publisher)},
                            {QStringLiteral("enabled"), 1}});
        }
        return;
    }
    for (const StandardSeed& seed : kSeedStandards) {
        db.execute(QStringLiteral("INSERT OR IGNORE INTO industry_standard(standard_no, "
                                   "standard_name, replace_standard_no, publisher, enabled) "
                                   "VALUES(?,?,?,?,1)"),
                   {QString::fromUtf8(seed.no), QString::fromUtf8(seed.name),
                    seed.replace ? QString::fromUtf8(seed.replace) : QString(),
                    QString::fromUtf8(seed.publisher)});
    }
}

void seedSettings(Database& db) {
    if (countRows(db, QStringLiteral("evaluation_settings")) > 0) return;
    for (const SettingsSeed& seed : kSeedSettings) {
        db.execute(QStringLiteral("INSERT INTO evaluation_settings(evaluation_level, "
                                   "exposure_method, workpiece_type, material, standard_no, "
                                   "acceptance_criteria, is_active) VALUES(?,?,?,?,?,?,1)"),
                   {QString::fromUtf8(seed.level), QString::fromUtf8(seed.exposureMethod),
                    QStringLiteral("管道环焊缝"), QString::fromUtf8(seed.material),
                    QStringLiteral("SY/T 4109-2020"), QString::fromUtf8(seed.criteria)});
    }
}

void seedRules(Database& db, Repository* repo) {
    if (countRows(db, QStringLiteral("evaluation_rule")) > 0) return;

    // 按 evaluation_level 找到刚插入的 settings_id。
    QHash<QString, qint64> byLevel;
    for (const QVariantMap& row :
         db.query(QStringLiteral("SELECT id, evaluation_level FROM evaluation_settings "
                                 "ORDER BY id"))) {
        byLevel.insert(row.value(QStringLiteral("evaluation_level")).toString(),
                       row.value(QStringLiteral("id")).toLongLong());
    }

    struct Plan {
        const char* level;
        const RuleSeed* rules;
        int count;
    };
    const Plan plans[] = {
        {"Ⅰ级", kSeedRules1, int(std::size(kSeedRules1))},
        {"Ⅱ级", kSeedRules2, int(std::size(kSeedRules2))},
        {"Ⅲ级", kSeedRules3, int(std::size(kSeedRules3))},
    };

    for (const Plan& plan : plans) {
        const qint64 settingsId = byLevel.value(QString::fromUtf8(plan.level), 0);
        if (settingsId == 0) continue;
        for (int i = 0; i < plan.count; ++i) {
            const RuleSeed& rule = plan.rules[i];
            if (repo != nullptr) {
                repo->saveRule(QVariantMap{{QStringLiteral("settings_id"), settingsId},
                                           {QStringLiteral("class_id"), QVariant()},
                                           {QStringLiteral("metric"),
                                            QString::fromUtf8(rule.metric)},
                                           {QStringLiteral("operator"), QString::fromUtf8(rule.op)},
                                           {QStringLiteral("threshold"), rule.threshold},
                                           {QStringLiteral("severity_level"), rule.severity},
                                           {QStringLiteral("is_over_limit"),
                                            rule.overLimit ? 1 : 0}});
                continue;
            }
            db.execute(QStringLiteral("INSERT INTO evaluation_rule(settings_id, class_id, metric, "
                                       "operator, threshold, severity_level, is_over_limit) "
                                       "VALUES(?, NULL, ?, ?, ?, ?, ?)"),
                       {settingsId, QString::fromUtf8(rule.metric), QString::fromUtf8(rule.op),
                        rule.threshold, rule.severity, rule.overLimit ? 1 : 0});
        }
    }
}

void seedAppSettings(Database& db) {
    if (countRows(db, QStringLiteral("app_setting")) > 0) return;
    const QVariantMap defaults = defaultSettings();
    for (auto it = defaults.cbegin(); it != defaults.cend(); ++it)
        db.setSetting(it.key(), it.value());
}

}  // namespace weld