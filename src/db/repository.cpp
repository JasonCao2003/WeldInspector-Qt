#include "db/repository.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageWriter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "core/imaging_defaults.h"

namespace weld {
namespace {

bool pendingAnomaly(const QString& name) {
    return name==QStringLiteral("异常（待定位）");
}

// -- QVariant ↔ std::optional ------------------------------------------------
//
// database.cpp 的 readRow 把 SQL NULL 落成 invalid QVariant，所以
// 「读」这一侧只要判 isValid()。反过来「写」这一侧必须显式给 QVariant()，
// 因为 bindValue 见到 invalid 才绑 null。

/// 取 int；NULL ⇒ nullopt。
std::optional<int> optInt(const QVariant& value) {
    if (!value.isValid() || value.isNull()) return std::nullopt;
    return value.toInt();
}

std::optional<qint64> optId(const QVariant& value) {
    if (!value.isValid() || value.isNull()) return std::nullopt;
    return value.toLongLong();
}

/// 取 bool；NULL ⇒ nullopt（三态语义，不能退化成 false）。
std::optional<bool> optBool(const QVariant& value) {
    if (!value.isValid() || value.isNull()) return std::nullopt;
    return value.toBool();
}

/// optional → QVariant，空 ⇒ invalid QVariant（绑成 SQL NULL）。
QVariant varOf(const std::optional<double>& value) {
    return value.has_value() ? QVariant(*value) : QVariant();
}

QVariant varOf(const std::optional<int>& value) {
    return value.has_value() ? QVariant(*value) : QVariant();
}

QVariant varOf(const std::optional<qint64>& value) {
    return value.has_value() ? QVariant(*value) : QVariant();
}

/// 三态落库：true → 1、false → 0、nullopt → SQL NULL。
/// 与 Python 的 `None if x is None else int(x)` 一致 ——
/// **不能把「未定级」写成 0**，那会被判据当成「合格」。
QVariant varOf(const std::optional<bool>& value) {
    if (!value.has_value()) return QVariant();
    return QVariant(*value ? 1 : 0);
}

/// 判定用的**有效**像素间距(mm/px)：DICOM 标签 > 设备缺省 0.0313。
///
/// ⚠️ 与复核页刻度尺同一口径（见 core/imaging_defaults.h）：
///    1. DICOM 标签 `(0028,0030) PixelSpacing` / `(0018,1164) ImagerPixelSpacing`
///       —— 由 core/decode 采集进 `metadata.tags`；
///    2. 没有 → 设备缺省 0.0313，而不是让 mm 指标留空。
///
/// 不再有「人工标定」这一档：间距只认 DICOM 标签或设备缺省，
/// `pixel_size_mm` 列已废弃、不再参与换算。
///
/// 注意：这只是**判定**这一侧的口径。core/rules.cpp 的 computeMetrics 仍
/// 遵守「传 nullopt ⇒ mm 留空」的约定，这里保证传进去的永远不是 nullopt。
std::optional<double> effectivePixelSizeMm(const QVariantMap& image) {
    const QVariant metadata = image.value(QStringLiteral("metadata"));
    if (metadata.canConvert<QVariantMap>()) {
        const QVariantList tags =
            metadata.toMap().value(QStringLiteral("tags")).toList();
        for (const QVariant& entry : tags) {
            const QVariantMap tag = entry.toMap();
            const QString name = tag.value(QStringLiteral("name")).toString();
            if (name != QLatin1String("PixelSpacing") &&
                name != QLatin1String("ImagerPixelSpacing")) {
                continue;
            }
            // 值可能是 "0.0313\0.0313"，也可能是解码端清洗后的 "0.0313 / 0.0313"。
            QString value = tag.value(QStringLiteral("value")).toString().trimmed();
            value.replace(QStringLiteral(" / "), QStringLiteral("\\"));
            bool ok = false;
            const double first = value.split(QLatin1Char('\\')).first().trimmed().toDouble(&ok);
            if (ok && first > 0.0) return first;
        }
    }
    return kDefaultPixelSpacingMm;
}

/// 缺陷快照要记的字段。与 Python 的 _defect_snapshot 逐字对应。
QVariantMap defectSnapshot(const QVariantMap& row) {
    static const char* kKeys[] = {"class_name", "confidence", "severity_level",
                                  "is_over_limit", "x_min", "y_min", "x_max",
                                  "y_max", "status", "source"};
    QVariantMap out;
    for (const char* key : kKeys) {
        const QString name = QString::fromLatin1(key);
        // Python 是 `if k in row.keys()` —— 列不存在就跳过，不补默认值。
        if (row.contains(name)) out.insert(name, row.value(name));
    }
    return out;
}

/// map / list → JSON 文本；空 map ⇒ invalid QVariant（写 NULL）。
///
/// 用 QJsonDocument 而不是手拼字符串：metadata 里带引号、换行、中文都很常见，
/// 手拼必出坑。
QVariant jsonOrNull(const QVariantMap& value) {
    if (value.isEmpty()) return QVariant();
    return QString::fromUtf8(
        QJsonDocument::fromVariant(value).toJson(QJsonDocument::Compact));
}

QVariant jsonOrNull(const QVariantList& value) {
    if (value.isEmpty()) return QVariant();
    return QString::fromUtf8(
        QJsonDocument::fromVariant(value).toJson(QJsonDocument::Compact));
}

/// QStringList → JSON 数组文本。空表 ⇒ NULL。
QVariant jsonOrNull(const QStringList& value) {
    if (value.isEmpty()) return QVariant();
    QVariantList list;
    list.reserve(value.size());
    for (const QString& item : value) list << QVariant(item);
    return jsonOrNull(list);
}

/// JSON 文本 → QVariantMap；不是 JSON 对象就原样返回。
QVariantMap withParsedMetadata(QVariantMap row) {
    if (row.isEmpty()) return row;
    const QVariant raw = row.value(QStringLiteral("metadata"));
    if (!raw.isValid() || raw.isNull()) {
        row.insert(QStringLiteral("metadata"), QVariant());
        return row;
    }
    const QString text = raw.toString();
    if (text.isEmpty()) {
        row.insert(QStringLiteral("metadata"), QVariant());
        return row;
    }
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &error);
    if (error.error == QJsonParseError::NoError && doc.isObject()) {
        row.insert(QStringLiteral("metadata"), doc.object().toVariantMap());
    } else if (error.error == QJsonParseError::NoError && doc.isArray()) {
        row.insert(QStringLiteral("metadata"), doc.array().toVariantList());
    } else {
        // 解析不了就给个空壳，别让整个列表页炸掉（Python 同样回退到 {"tags": []}）。
        QVariantMap fallback;
        fallback.insert(QStringLiteral("tags"), QVariantList());
        row.insert(QStringLiteral("metadata"), fallback);
    }
    return row;
}

/// 只保留白名单里的键，且保持调用方给定的顺序（QVariantMap 本身按键排序，
/// Python dict 保插入序 —— 这里排序对 UPDATE 无影响）。
QVariantMap pickFields(const QVariantMap& fields, const QStringList& allowed) {
    QVariantMap out;
    for (const QString& key : allowed) {
        if (fields.contains(key)) out.insert(key, fields.value(key));
    }
    return out;
}

/// "col1 = ?, col2 = ?"。
QString assignmentClause(const QVariantMap& data) {
    QStringList parts;
    for (auto it = data.constBegin(); it != data.constEnd(); ++it)
        parts << it.key() + QStringLiteral(" = ?");
    return parts.join(QStringLiteral(", "));
}

QVariantList fieldValues(const QVariantMap& data) {
    QVariantList values;
    for (auto it = data.constBegin(); it != data.constEnd(); ++it)
        values << it.value();
    return values;
}

/// "col1, col2"（键名是白名单里的字面量，不是用户输入）。
QString columnList(const QVariantMap& data) {
    QStringList parts;
    for (auto it = data.constBegin(); it != data.constEnd(); ++it)
        parts << it.key();
    return parts.join(QStringLiteral(", "));
}

QString placeholderList(int count) {
    QStringList marks;
    for (int i = 0; i < count; ++i) marks << QStringLiteral("?");
    return marks.join(QStringLiteral(", "));
}

/// 生成 32 位小写十六进制 UUID（无连字符、无大括号），与 Python 的
/// `uuid.uuid4().hex` 同长度。
/// 文件名用 uuid 而不是原名，是为了避免两个同名文件互相覆盖。
///
/// 随机源是 QRandomGenerator::global()（进程内共享、已由 Qt 播种）。
///
/// ⚠️ 不要改回 `QUuid::Id128Bytes` + `QUuid::Id128` + `qToBigEndian`：
///    那两个枚举/别名是 Qt **6.6** 才引入的，而项目声明的最低版本是
///    Qt 6.5（`find_package(Qt6 6.5 REQUIRED)`），在 6.5 上直接编译失败。
///    这里也不需要 RFC 4122 的字节序语义 —— 文件名只要「32 位小写十六进制、
///    不重复」，按 quint32 拼四段即可，Qt 5/6 通吃。
QString uuidHex() {
    QRandomGenerator* generator = QRandomGenerator::global();
    QString out;
    out.reserve(32);
    for (int i = 0; i < 4; ++i) {
        out += QString::number(generator->generate(), 16)
                   .rightJustified(8, QLatin1Char('0'));
    }
    return out;
}

template <std::size_t N>
QString lookupLabel(const std::array<LabelEntry, N>& table, const QString& key) {
    for (const LabelEntry& entry : table) {
        if (key == QLatin1String(entry.key)) return QString::fromUtf8(entry.label);
    }
    return key;  // 未知值原样返回，界面会显示原始串，便于发现脏数据
}

/// 四舍五入到 n 位（与 Python round(x, n) 的口径一致，与 core/rules.cpp 同源）。
double roundTo(double value, int digits) {
    const double factor = std::pow(10.0, digits);
    return std::round(value * factor) / factor;
}

}  // namespace

QString statusLabel(const QString& status) { return lookupLabel(kStatusLabels, status); }
QString changeLabel(const QString& changeType) { return lookupLabel(kChangeLabels, changeType); }
QString regionLabel(const QString& regionType) { return lookupLabel(kRegionLabels, regionType); }

QString sourceLabel(const QString& source) {
    if (source == QLatin1String(SOURCE_MANUAL)) return QStringLiteral("人工");
    if (source == QLatin1String(SOURCE_REVIEW)) return QStringLiteral("复核");
    if (source == QLatin1String(SOURCE_AI)) return QStringLiteral("AI");
    return source;  ///< 认不出的原样显示，别吞掉
}

QString datetimeNowCompact() {
    // Python: datetime.now().strftime("%Y%m%d%H%M%S%f")[:16]
    // 即 yyyyMMddHHmmss + 毫秒的前两位（微秒的两位）。
    return QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMddHHmmsszz"));
}

// ======================================================================
// 构造
// ======================================================================

Repository::Repository(Database& db, const QString& dataDir)
    : db_(db), dataDir_(QDir::cleanPath(dataDir)) {
    imagesDir_ = dataDir_ + QStringLiteral("/") + QString::fromLatin1(SUBDIR_IMAGES);
    previewsDir_ = dataDir_ + QStringLiteral("/") + QString::fromLatin1(SUBDIR_PREVIEWS);
    // 幂等：重复构造（切换数据目录）不会报错。
    QDir().mkpath(imagesDir_);
    QDir().mkpath(previewsDir_);
}

void Repository::executeOrThrow(const QString& sql, const QVariantList& params) {
    if (db_.execute(sql, params)) return;
    throw std::runtime_error(
        QStringLiteral("SQL 执行失败：%1\n语句：%2").arg(db_.lastError(), sql.simplified())
            .toStdString());
}

qint64 Repository::insertOrThrow(const QString& sql, const QVariantList& params) {
    const qint64 id = db_.insert(sql, params);
    // insert() 失败返回 0（rowid 从 1 起，所以 0 只可能是失败）。
    if (id == 0) {
        throw std::runtime_error(
            QStringLiteral("SQL 插入失败：%1\n语句：%2").arg(db_.lastError(), sql.simplified())
                .toStdString());
    }
    return id;
}

// ======================================================================
// 缺陷类别
// ======================================================================

void Repository::syncDefectClasses(const QStringList& classNames, bool /*replace*/) {
    // replace 参数在 Python 版里也是收下不用的（同步策略由「名字是否已存在」
    // 决定），保留是为了不破坏调用方签名。
    //
    // ⚠️ 与 Python 版一样的限制：model_label 有 UNIQUE 约束，所以**重排**
    //    类别顺序会撞约束（先改 porosity→0 时 crack 还占着 0），整笔事务回滚。
    //    追加新类别、或者顺序不变时没问题 —— 而实际场景里换模型基本只会
    //    追加，权重作者很少重排 CLASS_NAMES。
    const QSet<QString> existing = [this]() {
        QSet<QString> names;
        for (const QVariantMap& row : listDefectClasses())
            names.insert(row.value(QStringLiteral("name")).toString());
        return names;
    }();

    auto tx = db_.transaction();
    for (int index = 0; index < classNames.size(); ++index) {
        const QString name = classNames.at(index);
        if (existing.contains(name)) {
            // 只同步 model_label：人工填的 code / shape_type / severity_default 要留住。
            executeOrThrow(QStringLiteral("UPDATE defect_class SET model_label = ? WHERE name = ?"),
                           {index, name});
        } else {
            executeOrThrow(QStringLiteral("INSERT INTO defect_class(model_label, name, enabled) "
                                          "VALUES(?, ?, 1)"),
                           {index, name});
        }
    }
    tx.commit();
}

QVector<QVariantMap> Repository::listDefectClasses(bool onlyEnabled) {
    QString sql = QStringLiteral("SELECT * FROM defect_class");
    if (onlyEnabled) sql += QStringLiteral(" WHERE enabled = 1");
    sql += QStringLiteral(" ORDER BY model_label");
    return db_.query(sql);
}

QMap<QString, qint64> Repository::classNameMap() {
    QMap<QString, qint64> result;
    for (const QVariantMap& row : listDefectClasses())
        result.insert(row.value(QStringLiteral("name")).toString(),
                      row.value(QStringLiteral("class_id")).toLongLong());
    return result;
}

void Repository::updateDefectClass(qint64 classId, const QVariantMap& fields) {
    // 白名单来自 Python 的 allowed 集合。白名单外的键**静默忽略**而不是报错：
    // 调用方（对话框）传的是整个 values()，多带几个键是常态。
    const QStringList allowed = {QStringLiteral("code"), QStringLiteral("category"),
                                 QStringLiteral("shape_type"), QStringLiteral("severity_default"),
                                 QStringLiteral("severity_standard"),
                                 QStringLiteral("description"), QStringLiteral("enabled")};
    const QVariantMap data = pickFields(fields, allowed);
    if (data.isEmpty()) return;

    QVariantList params = fieldValues(data);
    params << classId;
    executeOrThrow(
        QStringLiteral("UPDATE defect_class SET %1 WHERE class_id = ?").arg(assignmentClause(data)),
        params);
}

// ======================================================================
// 模型
// ======================================================================

QVector<QVariantMap> Repository::listModels() {
    return db_.query(
        QStringLiteral("SELECT * FROM model_registry ORDER BY is_active DESC, model_id"));
}

QVariantMap Repository::activeModel() {
    return db_.queryOne(
        QStringLiteral("SELECT * FROM model_registry WHERE is_active = 1 LIMIT 1"));
}

qint64 Repository::registerModel(const QString& modelName, const QString& version,
                                 const QString& onnxPath, const QStringList& classNames,
                                 const QString& backbone, double confDefault,
                                 double iouDefault, double scoreThresh,
                                 int detectionsPerImage, std::optional<double> mAP,
                                 bool isActive, const QString& remark) {
    // 「先全灭再点亮」+ 插入必须在同一事务里，否则中途失败会留下一堆
    // is_active = 1 的行，activeModel() 只能随机挑一个。
    auto tx = db_.transaction();
    if (isActive)
        executeOrThrow(QStringLiteral("UPDATE model_registry SET is_active = 0"));

    executeOrThrow(QStringLiteral(
                       "INSERT INTO model_registry(model_name, version, algorithm, backbone, "
                       "onnx_path, class_names, conf_default, iou_default, score_thresh, "
                       "detections_per_image, mAP, deployment_status, is_active, remark) "
                       "VALUES(?, ?, 'Faster R-CNN', ?, ?, ?, ?, ?, ?, ?, ?, 'deployed', ?, ?) "
                       "ON CONFLICT(model_name, version) DO UPDATE SET "
                       "backbone = excluded.backbone, onnx_path = excluded.onnx_path, "
                       "class_names = excluded.class_names, conf_default = excluded.conf_default, "
                       "iou_default = excluded.iou_default, score_thresh = excluded.score_thresh, "
                       "detections_per_image = excluded.detections_per_image, "
                       "mAP = excluded.mAP, deployment_status = excluded.deployment_status, "
                       "is_active = excluded.is_active, remark = excluded.remark"),
                   {modelName, version, backbone, onnxPath,
                    jsonOrNull(classNames), confDefault, iouDefault, scoreThresh,
                    detectionsPerImage, varOf(mAP), isActive ? 1 : 0, remark});

    const QVariantMap row =
        db_.queryOne(QStringLiteral("SELECT model_id FROM model_registry "
                                    "WHERE model_name = ? AND version = ?"),
                     {modelName, version});
    if (row.isEmpty())
        throw std::runtime_error("模型登记后查不到 model_id，事务已回滚。");
    const qint64 modelId = row.value(QStringLiteral("model_id")).toLongLong();
    tx.commit();
    return modelId;
}

void Repository::setActiveModel(qint64 modelId) {
    auto tx = db_.transaction();
    executeOrThrow(QStringLiteral("UPDATE model_registry SET is_active = 0"));
    executeOrThrow(QStringLiteral("UPDATE model_registry SET is_active = 1 WHERE model_id = ?"),
                   {modelId});
    tx.commit();
}

void Repository::updateModel(qint64 modelId, const QVariantMap& fields) {
    const QStringList allowed = {
        QStringLiteral("model_name"), QStringLiteral("version"), QStringLiteral("backbone"),
        QStringLiteral("onnx_path"), QStringLiteral("class_names"), QStringLiteral("conf_default"),
        QStringLiteral("iou_default"), QStringLiteral("score_thresh"),
        QStringLiteral("detections_per_image"), QStringLiteral("mAP"),
        QStringLiteral("deployment_status"), QStringLiteral("remark")};
    QVariantMap data = pickFields(fields, allowed);
    if (data.isEmpty()) return;

    // class_names 是 JSON 数组文本；调用方可能直接传 QStringList。
    const QVariant names = data.value(QStringLiteral("class_names"));
    if (names.typeId() == QMetaType::QStringList)
        data.insert(QStringLiteral("class_names"), jsonOrNull(names.toStringList()));

    QVariantList params = fieldValues(data);
    params << modelId;
    executeOrThrow(QStringLiteral("UPDATE model_registry SET %1 WHERE model_id = ?")
                       .arg(assignmentClause(data)),
                   params);
}

void Repository::deleteModel(qint64 modelId) {
    executeOrThrow(QStringLiteral("DELETE FROM model_registry WHERE model_id = ?"), {modelId});
}

// ======================================================================
// 行业标准 / 评定设置
// ======================================================================

QVector<QVariantMap> Repository::listStandards() {
    return db_.query(QStringLiteral("SELECT * FROM industry_standard WHERE enabled = 1 "
                                    "ORDER BY standard_no"));
}

qint64 Repository::upsertStandard(const QVariantMap& fields) {
    const QStringList allowed = {
        QStringLiteral("standard_no"), QStringLiteral("standard_name"),
        QStringLiteral("replace_standard_no"), QStringLiteral("adoption_no"),
        QStringLiteral("publisher"), QStringLiteral("approval_date"),
        QStringLiteral("implementation_date"), QStringLiteral("enabled")};
    const QVariantMap data = pickFields(fields, allowed);

    const QString standardNo = data.value(QStringLiteral("standard_no")).toString().trimmed();
    if (standardNo.isEmpty()) throw std::runtime_error("standard_no 不能为空");

    const QVariantMap existing =
        db_.queryOne(QStringLiteral("SELECT id FROM industry_standard WHERE standard_no = ?"),
                     {standardNo});
    if (!existing.isEmpty()) {
        if (!data.isEmpty()) {
            QVariantMap updateData = data;
            updateData.insert(QStringLiteral("standard_no"), standardNo);
            QVariantList params = fieldValues(updateData);
            params << standardNo;
            executeOrThrow(QStringLiteral("UPDATE industry_standard SET %1 WHERE standard_no = ?")
                               .arg(assignmentClause(updateData)),
                           params);
        }
        return existing.value(QStringLiteral("id")).toLongLong();
    }

    // ⚠️ standardNo 取自 data，所以它必然已在列里 —— 这里不能再补一个 `?`，
    //    否则就是「N 个占位符配 N+1 个值」（Python 版就踩了这个坑：
    //    INSERT 的 values 多拼了一个 no，直接 sqlite3.ProgrammingError）。
    //    列与值一律由同一个 map 生成，不可能对不上。
    return insertOrThrow(QStringLiteral("INSERT INTO industry_standard(%1) VALUES(%2)")
                             .arg(columnList(data), placeholderList(data.size())),
                         fieldValues(data));
}

QVector<QVariantMap> Repository::listSettings(bool onlyActive) {
    QString sql = QStringLiteral("SELECT * FROM evaluation_settings");
    if (onlyActive) sql += QStringLiteral(" WHERE is_active = 1");
    sql += QStringLiteral(" ORDER BY id");
    return db_.query(sql);
}

qint64 Repository::saveSettings(const QVariantMap& fields) {
    const QStringList allowed = {
        QStringLiteral("evaluation_level"), QStringLiteral("exposure_method"),
        QStringLiteral("workpiece_type"), QStringLiteral("pipe_diameter_min"),
        QStringLiteral("pipe_diameter_max"), QStringLiteral("wall_thickness_min"),
        QStringLiteral("wall_thickness_max"), QStringLiteral("material"),
        QStringLiteral("standard_no"), QStringLiteral("acceptance_criteria"),
        QStringLiteral("is_active")};

    // ⚠️ 与 saveRule 同理：Python 的 allowed 里没有 "id"，pop 永远拿到 None，
    // 编辑会插一条新配置。这里按调用方语义（带 id 就是改）实现。
    std::optional<qint64> settingsId = optId(fields.value(QStringLiteral("id")));
    QVariantMap data = pickFields(fields, allowed);

    // acceptance_criteria 允许直接传 map / list，序列化成 JSON。
    const QVariant criteria = data.value(QStringLiteral("acceptance_criteria"));
    if (criteria.typeId() == QMetaType::QVariantMap)
        data.insert(QStringLiteral("acceptance_criteria"), jsonOrNull(criteria.toMap()));
    else if (criteria.typeId() == QMetaType::QVariantList)
        data.insert(QStringLiteral("acceptance_criteria"), jsonOrNull(criteria.toList()));

    if (!settingsId.has_value()) {
        if (data.isEmpty())
            throw std::runtime_error("评定配置不能为空。");
        return insertOrThrow(QStringLiteral("INSERT INTO evaluation_settings(%1) VALUES(%2)")
                                 .arg(columnList(data), placeholderList(data.size())),
                             fieldValues(data));
    }
    if (!data.isEmpty()) {
        QVariantList params = fieldValues(data);
        params << *settingsId;
        executeOrThrow(QStringLiteral("UPDATE evaluation_settings SET %1 WHERE id = ?")
                           .arg(assignmentClause(data)),
                       params);
    }
    return *settingsId;
}

void Repository::deleteSettings(qint64 settingsId) {
    // evaluation_rule 上有 ON DELETE CASCADE，判据会跟着一起删。
    executeOrThrow(QStringLiteral("DELETE FROM evaluation_settings WHERE id = ?"), {settingsId});
}

QVector<QVariantMap> Repository::listRules(qint64 settingsId) {
    return db_.query(QStringLiteral(
        "SELECT rule_id, settings_id, class_id, metric, operator, threshold, severity_level, "
        "is_over_limit, remark FROM evaluation_rule WHERE settings_id = ? ORDER BY rule_id"),
        {settingsId});
}

std::vector<Rule> Repository::loadRuleStructs(qint64 settingsId) {
    std::vector<Rule> rules;
    for (const QVariantMap& row : listRules(settingsId)) {
        Rule rule;
        rule.ruleId = row.value(QStringLiteral("rule_id")).toLongLong();
        rule.settingsId = row.value(QStringLiteral("settings_id")).toLongLong();
        rule.classId = optId(row.value(QStringLiteral("class_id")));
        rule.metric = row.value(QStringLiteral("metric")).toString();
        rule.op = row.value(QStringLiteral("operator")).toString();
        rule.threshold = row.value(QStringLiteral("threshold")).toDouble();
        rule.severityLevel = optInt(row.value(QStringLiteral("severity_level")));
        rule.isOverLimit = row.value(QStringLiteral("is_over_limit")).toBool();
        rule.remark = row.value(QStringLiteral("remark")).toString();
        rules.push_back(rule);
    }
    return rules;
}

qint64 Repository::saveRule(const QVariantMap& fields) {
    const QStringList allowed = {
        QStringLiteral("settings_id"), QStringLiteral("class_id"), QStringLiteral("metric"),
        QStringLiteral("operator"), QStringLiteral("threshold"),
        QStringLiteral("severity_level"), QStringLiteral("is_over_limit"),
        QStringLiteral("remark")};
    // ⚠️ Python 是 data.pop("id", None)，而 "id" 又不在 allowed 里，
    // 所以 Python 版的「编辑」其实永远走 INSERT（每编辑一次多一条判据）。
    // 这里按调用方语义实现：带 rule_id（兼容写法 id）就是改，不带就是新增。
    std::optional<qint64> ruleId = optId(fields.value(QStringLiteral("rule_id")));
    if (!ruleId.has_value()) ruleId = optId(fields.value(QStringLiteral("id")));
    const QVariantMap data = pickFields(fields, allowed);

    if (!ruleId.has_value()) {
        if (data.isEmpty()) throw std::runtime_error("判据内容不能为空。");
        return insertOrThrow(QStringLiteral("INSERT INTO evaluation_rule(%1) VALUES(%2)")
                                 .arg(columnList(data), placeholderList(data.size())),
                             fieldValues(data));
    }
    if (!data.isEmpty()) {
        QVariantList params = fieldValues(data);
        params << *ruleId;
        executeOrThrow(QStringLiteral("UPDATE evaluation_rule SET %1 WHERE rule_id = ?")
                           .arg(assignmentClause(data)),
                       params);
    }
    return *ruleId;
}

void Repository::deleteRule(qint64 ruleId) {
    executeOrThrow(QStringLiteral("DELETE FROM evaluation_rule WHERE rule_id = ?"), {ruleId});
}

// ======================================================================
// 影像
// ======================================================================

qint64 Repository::createImage(const NewImage& params) {
    // ⚠️ image_no = "IMG" + 时间戳（精度只到 10ms）。批量导入 / 连续建记录如果
    //    落在同一个 10ms 里就会撞 UNIQUE(image_no) —— 撞了给序号后缀顺延，
    //    直到不冲突为止。
    QString imageNo = QStringLiteral("IMG") + datetimeNowCompact();
    int suffix = 1;
    while (!db_
                .queryOne(QStringLiteral("SELECT 1 FROM image_record WHERE image_no = ?"),
                          {imageNo})
                .isEmpty()) {
        ++suffix;
        imageNo =
            QStringLiteral("IMG") + datetimeNowCompact() + QStringLiteral("-%1").arg(suffix);
    }
    return insertOrThrow(QStringLiteral(
                             "INSERT INTO image_record(image_no, file_name, file_path, "
                             "file_format, file_size, width, height, image_type, source_type, "
                             "detect_status, model_id, model_version, conf_threshold, "
                             "standard_no, settings_id, metadata, operator, remark) "
                             "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"),
                         {imageNo, params.fileName, params.filePath, params.fileFormat,
                          varOf(params.fileSize), varOf(params.width), varOf(params.height),
                          params.imageType, params.sourceType, params.status,
                          varOf(params.modelId), params.modelVersion, varOf(params.confThreshold),
                          params.standardNo, varOf(params.settingsId),
                          jsonOrNull(params.metadata), params.operatorName, params.remark});
}

QVariantMap Repository::getImage(qint64 imageId) {
    return withParsedMetadata(
        db_.queryOne(QStringLiteral("SELECT * FROM image_record WHERE image_id = ?"), {imageId}));
}

void Repository::updateImage(qint64 imageId, const QVariantMap& fields) {
    const QStringList allowed = {
        QStringLiteral("preview_path"), QStringLiteral("file_format"), QStringLiteral("file_size"),
        QStringLiteral("width"), QStringLiteral("height"), QStringLiteral("resolution"),
        QStringLiteral("pixel_size_mm"), QStringLiteral("image_type"),
        QStringLiteral("source_type"), QStringLiteral("detect_status"),
        QStringLiteral("quality_grade"), QStringLiteral("defect_count"), QStringLiteral("model_id"),
        QStringLiteral("model_version"), QStringLiteral("conf_threshold"),
        QStringLiteral("standard_no"), QStringLiteral("settings_id"), QStringLiteral("metadata"),
        QStringLiteral("inference_ms"), QStringLiteral("operator"), QStringLiteral("inspector"),
        QStringLiteral("remark"), QStringLiteral("reviewed_at"), QStringLiteral("deleted_at")};
    QVariantMap data = pickFields(fields, allowed);

    const QVariant metadata = data.value(QStringLiteral("metadata"));
    if (metadata.typeId() == QMetaType::QVariantMap)
        data.insert(QStringLiteral("metadata"), jsonOrNull(metadata.toMap()));
    else if (metadata.typeId() == QMetaType::QVariantList)
        data.insert(QStringLiteral("metadata"), jsonOrNull(metadata.toList()));

    if (data.isEmpty()) return;

    QVariantList params = fieldValues(data);
    params << imageId;
    executeOrThrow(
        QStringLiteral("UPDATE image_record SET %1 WHERE image_id = ?").arg(assignmentClause(data)),
        params);
}

QString Repository::buildImageFilter(const QString& status, const QString& keyword,
                                     bool includeDeleted, QVariantList& params) const {
    QStringList where;
    if (!includeDeleted) where << QStringLiteral("deleted_at IS NULL");

    if (!status.isEmpty()) {
        if (status == QLatin1String(STATUS_FINISHED_ALIAS)) {
            // 「finished」是查询层的别名：completed + reviewed 一起查。
            QStringList marks;
            for (const char* item : FINISHED_STATUSES) {
                marks << QStringLiteral("?");
                params << QString::fromLatin1(item);
            }
            where << QStringLiteral("detect_status IN (%1)").arg(marks.join(QStringLiteral(",")));
        } else {
            where << QStringLiteral("detect_status = ?");
            params << status;
        }
    }
    if (!keyword.isEmpty()) {
        where << QStringLiteral("file_name LIKE ?");
        params << QStringLiteral("%%%1%%").arg(keyword);
    }
    if (where.isEmpty()) return QString();
    return QStringLiteral(" WHERE ") + where.join(QStringLiteral(" AND "));
}

QVector<QVariantMap> Repository::listImages(const QString& status, const QString& keyword,
                                            bool includeDeleted, int limit, int offset) {
    QVariantList params;
    const QString clause = buildImageFilter(status, keyword, includeDeleted, params);
    params << limit << offset;

    QVector<QVariantMap> rows = db_.query(
        QStringLiteral("SELECT * FROM image_record%1 ORDER BY created_at DESC, image_id DESC "
                       "LIMIT ? OFFSET ?")
            .arg(clause),
        params);
    for (QVariantMap& row : rows) row = withParsedMetadata(row);
    return rows;
}

int Repository::countImages(const QString& status, const QString& keyword, bool includeDeleted) {
    QVariantList params;
    const QString clause = buildImageFilter(status, keyword, includeDeleted, params);
    return db_.scalar(QStringLiteral("SELECT COUNT(*) FROM image_record%1").arg(clause), params, 0)
        .toInt();
}

void Repository::softDeleteImage(qint64 imageId) {
    // 影像与它名下所有有效缺陷必须一起改：只删影像会让缺陷变成孤儿，
    // 而复核页是按 image_id 查缺陷的，孤儿缺陷既看不见也删不掉。
    auto tx = db_.transaction();
    executeOrThrow(QStringLiteral("UPDATE image_record SET deleted_at = ? WHERE image_id = ?"),
                   {now(), imageId});
    executeOrThrow(QStringLiteral("UPDATE defect_result SET status = ?, comment = ? "
                                  "WHERE image_id = ? AND status = ?"),
                   {QString::fromLatin1(DEFECT_DELETED), QStringLiteral("图像已删除"), imageId,
                    QString::fromLatin1(DEFECT_ACTIVE)});
    tx.commit();
}

void Repository::restoreImage(qint64 imageId) {
    executeOrThrow(QStringLiteral("UPDATE image_record SET deleted_at = NULL WHERE image_id = ?"),
                   {imageId});
}

QString Repository::imageAbsPath(const QVariantMap& image, bool preview) {
    const QString key =
        QString::fromLatin1(preview ? "preview_path" : "file_path");
    QVariant raw = image.value(key);
    // Python 的 `image.get(key) or image.get("file_path")`：空串/None 也要回退。
    if (!raw.isValid() || raw.isNull() || raw.toString().isEmpty())
        raw = image.value(QStringLiteral("file_path"));
    const QString path = raw.toString();
    if (path.isEmpty()) return QString();
    return QDir::isAbsolutePath(path) ? path : dataDir_ + QLatin1Char('/') + path;
}

// ======================================================================
// 缺陷
// ======================================================================

int Repository::replaceAiDefects(qint64 imageId, const QVector<Detection>& detections,
                                 std::optional<qint64> modelId, const QString& modelVersion,
                                 double confThreshold, double inferenceMs) {
    const QMap<QString, qint64> classMap = classNameMap();

    auto tx = db_.transaction();
    // 先把旧的 ACTIVE AI 缺陷标删（MANUAL 人工补录的保留 —— 它不来自推理，
    // 重新检测不该把人工结论冲掉）。变更历史照记 DELETE，审计链不能断。
    const QVector<QVariantMap> old = db_.query(
        QStringLiteral("SELECT result_id, class_name, confidence, severity_level, x_min, y_min, "
                       "x_max, y_max, status FROM defect_result "
                       "WHERE image_id = ? AND source = ? AND status = ?"),
        {imageId, QString::fromLatin1(SOURCE_AI), QString::fromLatin1(DEFECT_ACTIVE)});
    for (const QVariantMap& row : old) {
        const qint64 resultId = row.value(QStringLiteral("result_id")).toLongLong();
        executeOrThrow(QStringLiteral("UPDATE defect_result SET status = ? WHERE result_id = ?"),
                       {QString::fromLatin1(DEFECT_DELETED), resultId});
        QVariantMap after;
        after.insert(QStringLiteral("status"), QString::fromLatin1(DEFECT_DELETED));
        appendLog(resultId, imageId, QString::fromLatin1(CHANGE_DELETE), defectSnapshot(row), after,
                  QStringLiteral("重新检测"));
    }

    QVector<qint64> inserted;
    inserted.reserve(detections.size());
    for (const Detection& det : detections) {
        // class_name 反查不到 class_id 时写 NULL（外键 ON DELETE SET NULL，
        // 不会挡插入），class_name 快照始终保留。
        QVariant classId;
        if (classMap.contains(det.className)) classId = classMap.value(det.className);
        inserted.append(insertOrThrow(
            QStringLiteral(
                "INSERT INTO defect_result(image_id, class_id, class_name, confidence, "
                "x_min, y_min, x_max, y_max, defect_area, source, status, model_id, "
                "model_version, conf_threshold, inference_ms) "
                "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"),
            {imageId, classId, det.className, det.confidence, det.x1, det.y1, det.x2,
             det.y2, pendingAnomaly(det.className) ? QVariant() : QVariant(det.area), QString::fromLatin1(SOURCE_AI),
             QString::fromLatin1(DEFECT_ACTIVE), varOf(modelId), modelVersion,
             confThreshold, inferenceMs}));
    }
    tx.commit();

    // -- 自动判定（设置 → 标准 → 评判依据）--------------------------------
    // AI 结果一落库就按影像所属评定配置的判据**定级并自动入库**：缺陷的
    // severity_level / is_over_limit，以及整图的 quality_grade。列表与复核页
    // 直接看到「N级」和评定结论，而不是留「未定级」等人工再判。
    if (std::any_of(detections.cbegin(),detections.cend(),[](const Detection& d){return pendingAnomaly(d.className);}))
        updateImage(imageId,{{QStringLiteral("quality_grade"),QStringLiteral("待定")}});
    const QVariantMap image = getImage(imageId);
    const std::optional<qint64> settingsId = optId(image.value(QStringLiteral("settings_id")));
    if (settingsId.has_value()) {
        const std::vector<Rule> rules = loadRuleStructs(*settingsId);
        const std::optional<double> pixelSize = effectivePixelSizeMm(image);
        // 该影像的全部**有效**缺陷（含人工补录 / 已复核的）—— 整图等级要算全，
        // 数量类判据也按它，与 judgeImage 同一口径。
        const QVector<QVariantMap> all = listDefects(imageId);
        const int count = int(std::count_if(all.cbegin(),all.cend(),[](const QVariantMap& row){
            return !pendingAnomaly(row.value(QStringLiteral("class_name")).toString());
        }));

        // 1) 本次插入的每条 AI 缺陷：按判据定级。
        // ⚠️ 只写本次插入的行 —— 人工补录与已复核（REVIEW）的缺陷不被动，
        //    重跑检测不会冲掉人工结论。
        auto judgeTx = db_.transaction();
        for (int i = 0; i < detections.size(); ++i) {
            const Detection& det = detections.at(i);
            if (pendingAnomaly(det.className)) continue;
            const DefectMetrics metrics =
                computeMetrics(det.x1, det.y1, det.x2, det.y2, pixelSize);
            std::optional<qint64> classId;
            if (classMap.contains(det.className)) classId = classMap.value(det.className);
            const Judgement judgement = evaluateDefect(metrics, rules, classId, count);
            executeOrThrow(QStringLiteral("UPDATE defect_result SET severity_level = ?, "
                                          "is_over_limit = ? WHERE result_id = ?"),
                           {varOf(judgement.severityLevel), varOf(judgement.isOverLimit),
                            inserted.at(i)});
        }
        judgeTx.commit();

        // 2) 整图质量等级：也自动落库（与复核页「规则建议」同一算法）。
        std::vector<Judgement> judgements;
        judgements.reserve(all.size());
        bool hasPending=false;
        for (const QVariantMap& row : all) {
            if (pendingAnomaly(row.value(QStringLiteral("class_name")).toString())) {
                hasPending=true;
                continue;
            }
            const DefectMetrics metrics =
                computeMetrics(row.value(QStringLiteral("x_min")).toDouble(),
                               row.value(QStringLiteral("y_min")).toDouble(),
                               row.value(QStringLiteral("x_max")).toDouble(),
                               row.value(QStringLiteral("y_max")).toDouble(), pixelSize);
            judgements.push_back(evaluateDefect(
                metrics, rules, optId(row.value(QStringLiteral("class_id"))), count));
        }
        updateImage(imageId, {{QStringLiteral("quality_grade"), hasPending ? QStringLiteral("待定") : suggestGrade(judgements)}});
    }

    return detections.size();
}

qint64 Repository::addManualDefect(qint64 imageId, const QString& className,
                                   const DefectBox& box, std::optional<double> confidence,
                                   std::optional<int> severityLevel,
                                   std::optional<bool> isOverLimit, const QString& comment,
                                   const QString& operatorName, const QString& source) {
    // 来源：显式给了就用（复核对话框可改），否则人工补录一律 MANUAL。
    const QString effectiveSource =
        source.isEmpty() ? QString::fromLatin1(SOURCE_MANUAL) : source;
    QVariant classId;
    const QMap<QString, qint64> classMap = classNameMap();
    if (classMap.contains(className)) classId = classMap.value(className);

    const double width = std::max(0.0, box.xMax - box.xMin);
    const double height = std::max(0.0, box.yMax - box.yMin);

    const QVariantMap image = getImage(imageId);
    // 有效间距 = DICOM 标签 > 设备缺省（见 effectivePixelSizeMm）。computeMetrics
    // 仍遵守「nullopt ⇒ mm 留空」的约定，这里传进去的永远不是 nullopt。
    const DefectMetrics metrics =
        computeMetrics(box.xMin, box.yMin, box.xMax, box.yMax,
                       effectivePixelSizeMm(image));

    qint64 resultId = 0;
    {
        auto tx = db_.transaction();
        resultId = insertOrThrow(
            QStringLiteral(
                "INSERT INTO defect_result(image_id, class_id, class_name, confidence, x_min, "
                "y_min, x_max, y_max, defect_area, width_mm, height_mm, area_mm2, length_mm, "
                "severity_level, is_over_limit, source, status, action_type, comment, reviewed_by, "
                "reviewed_at) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"),
            {imageId, classId, className, varOf(confidence), box.xMin, box.yMin, box.xMax,
             box.yMax, width * height, varOf(metrics.widthMm), varOf(metrics.heightMm),
             varOf(metrics.areaMm2), varOf(metrics.lengthMm), varOf(severityLevel),
             varOf(isOverLimit), effectiveSource,
             QString::fromLatin1(DEFECT_ACTIVE), QString::fromLatin1(CHANGE_ADD), comment,
             operatorName, now()});

        QVariantMap after;
        after.insert(QStringLiteral("className"), className);
        after.insert(QStringLiteral("box"),
                     QVariantList{box.xMin, box.yMin, box.xMax, box.yMax});
        after.insert(QStringLiteral("source"), effectiveSource);
        appendLog(resultId, imageId, QString::fromLatin1(CHANGE_ADD), QVariantMap(), after, comment,
                  operatorName);
        tx.commit();
    }
    refreshDefectCount(imageId);
    return resultId;
}

void Repository::modifyDefect(qint64 defectId, const QString& className,
                              std::optional<int> severityLevel, std::optional<bool> isOverLimit,
                              std::optional<DefectBox> box, const QString& reason,
                              const QString& operatorName, bool clearSeverityLevel,
                              bool clearOverLimit, const QString& source) {
    const QVariantMap current =
        db_.queryOne(QStringLiteral("SELECT * FROM defect_result WHERE result_id = ?"), {defectId});
    if (current.isEmpty())
        throw std::runtime_error(QStringLiteral("缺陷 %1 不存在").arg(defectId).toStdString());

    const qint64 imageId = current.value(QStringLiteral("image_id")).toLongLong();
    const QVariantMap image = getImage(imageId);
    const QVariantMap before = defectSnapshot(current);

    QVariantMap sets;
    sets.insert(QStringLiteral("action_type"), QString::fromLatin1(ACTION_MODIFY));
    sets.insert(QStringLiteral("comment"), reason);
    sets.insert(QStringLiteral("reviewed_by"), operatorName);
    sets.insert(QStringLiteral("reviewed_at"), now());

    QVariantMap after;
    QStringList changeTypes;

    // ⚠️ 优先级 CLASS > LEVEL > BOUND > NOTE，且**可以同时命中多个**：
    // 记一条日志会把「同时改了类别和等级」压成 CLASS，等级变更就丢了。
    // Python 版同样逐条记（severity 与 is_over_limit 都变时是两条 LEVEL）。
    const QString currentClass = current.value(QStringLiteral("class_name")).toString();
    if (!className.isEmpty() && className != currentClass) {
        sets.insert(QStringLiteral("class_name"), className);
        QVariant classId;
        const QMap<QString, qint64> classMap = classNameMap();
        if (classMap.contains(className)) classId = classMap.value(className);
        sets.insert(QStringLiteral("class_id"), classId);
        after.insert(QStringLiteral("className"), className);
        changeTypes << QString::fromLatin1(CHANGE_CLASS);
    }

    // ⚠️ 三个互斥分支：赋值 / 清空 / 不动。
    //    「改成 NULL」必须与「不传这个字段」区分开 —— 否则撤销
    //    「把未定级改成 2 级」时改不回 NULL，库里就永久多出一个
    //    谁也没定过的 2 级，而审计链上完全看不出这是撤销造成的。
    const std::optional<int> currentLevel = optInt(current.value(QStringLiteral("severity_level")));
    if (severityLevel.has_value()) {
        if (*severityLevel != currentLevel.value_or(-1)) {
            sets.insert(QStringLiteral("severity_level"), *severityLevel);
            after.insert(QStringLiteral("severityLevel"), *severityLevel);
            changeTypes << QString::fromLatin1(CHANGE_LEVEL);
        }
    } else if (clearSeverityLevel && currentLevel.has_value()) {
        // 只在真的有值时才清 —— 已经 NULL 的行不该多出一条「清空」日志。
        sets.insert(QStringLiteral("severity_level"), QVariant());
        after.insert(QStringLiteral("severityLevel"), QVariant());
        changeTypes << QString::fromLatin1(CHANGE_LEVEL);
    }

    // ⚠️ current 的 is_over_limit 是**三态**（NULL = 未定级）。
    // 这里刻意与 Python 版保持同样的口径：把 NULL 当作 false 比较 ——
    // 也就是说「未定级 → 明确判定为不超标」会被记成一次 LEVEL 变更。
    // 改成「NULL 与 false 视为不同」会让「未定级 → 合格」这条最常见的
    // 复核动作不留痕，比多记一条日志更糟。
    const std::optional<bool> currentOverLimit =
        optBool(current.value(QStringLiteral("is_over_limit")));
    if (isOverLimit.has_value()) {
        if (*isOverLimit != currentOverLimit.value_or(false)) {
            sets.insert(QStringLiteral("is_over_limit"), *isOverLimit ? 1 : 0);
            after.insert(QStringLiteral("isOverLimit"), *isOverLimit);
            changeTypes << QString::fromLatin1(CHANGE_LEVEL);
        }
    } else if (clearOverLimit && currentOverLimit.has_value()) {
        // 与 clearSeverityLevel 对称：明确回到「未定级」。
        sets.insert(QStringLiteral("is_over_limit"), QVariant());
        after.insert(QStringLiteral("isOverLimit"), QVariant());
        changeTypes << QString::fromLatin1(CHANGE_LEVEL);
    }

    if (box.has_value()) {
        DefectBox currentBox;
        currentBox.xMin = current.value(QStringLiteral("x_min")).toDouble();
        currentBox.yMin = current.value(QStringLiteral("y_min")).toDouble();
        currentBox.xMax = current.value(QStringLiteral("x_max")).toDouble();
        currentBox.yMax = current.value(QStringLiteral("y_max")).toDouble();

        if (*box != currentBox) {
            const DefectMetrics metrics = computeMetrics(
                box->xMin, box->yMin, box->xMax, box->yMax,
                effectivePixelSizeMm(image));
            sets.insert(QStringLiteral("x_min"), box->xMin);
            sets.insert(QStringLiteral("y_min"), box->yMin);
            sets.insert(QStringLiteral("x_max"), box->xMax);
            sets.insert(QStringLiteral("y_max"), box->yMax);
            sets.insert(QStringLiteral("defect_area"), metrics.areaPx2);
            sets.insert(QStringLiteral("width_mm"), varOf(metrics.widthMm));
            sets.insert(QStringLiteral("height_mm"), varOf(metrics.heightMm));
            sets.insert(QStringLiteral("area_mm2"), varOf(metrics.areaMm2));
            sets.insert(QStringLiteral("length_mm"), varOf(metrics.lengthMm));
            // ⚠️ 复核员改了位置 → 来源标记为 REVIEW（人工已介入）。
            //    只有**改位置**触发；改类别 / 等级 / 备注不算（那是别的维度）。
            //    已经是 REVIEW 的不重复写。
            //    ⚠️ 但**显式改了来源**（source 非空）时以显式值为准，这里不覆盖。
            if (source.isEmpty() &&
                current.value(QStringLiteral("source")).toString() !=
                    QLatin1String(SOURCE_REVIEW)) {
                sets.insert(QStringLiteral("source"), QString::fromLatin1(SOURCE_REVIEW));
                after.insert(QStringLiteral("source"), QString::fromLatin1(SOURCE_REVIEW));
            }
            after.insert(QStringLiteral("box"),
                         QVariantList{box->xMin, box->yMin, box->xMax, box->yMax});
            changeTypes << QString::fromLatin1(CHANGE_BOUND);
        }
    }

    // 显式改来源（复核对话框「来源」下拉）。空串 = 不改。
    const QString currentSource = current.value(QStringLiteral("source")).toString();
    if (!source.isEmpty() && source != currentSource) {
        sets.insert(QStringLiteral("source"), source);
        after.insert(QStringLiteral("source"), source);
        changeTypes << QString::fromLatin1(CHANGE_SOURCE);
    }

    // 什么都没改（只填了备注）也记一笔，否则用户的操作在审计链上凭空消失。
    if (changeTypes.isEmpty()) changeTypes << QString::fromLatin1(CHANGE_NOTE);

    {
        auto tx = db_.transaction();
        QVariantList params = fieldValues(sets);
        params << defectId;
        executeOrThrow(QStringLiteral("UPDATE defect_result SET %1 WHERE result_id = ?")
                           .arg(assignmentClause(sets)),
                       params);
        // 一条变更类型一行日志；before/after 带**全部**差异，不按类型裁剪。
        for (const QString& changeType : changeTypes)
            appendLog(defectId, imageId, changeType, before, after, reason, operatorName);
        tx.commit();
    }
    refreshDefectCount(imageId);
}

void Repository::deleteDefect(qint64 defectId, const QString& reason,
                              const QString& operatorName) {
    const QVariantMap current =
        db_.queryOne(QStringLiteral("SELECT * FROM defect_result WHERE result_id = ?"), {defectId});
    if (current.isEmpty())
        throw std::runtime_error(QStringLiteral("缺陷 %1 不存在").arg(defectId).toStdString());
    const qint64 imageId = current.value(QStringLiteral("image_id")).toLongLong();

    {
        auto tx = db_.transaction();
        executeOrThrow(QStringLiteral("UPDATE defect_result SET status = ?, action_type = ?, "
                                      "comment = ?, reviewed_by = ?, reviewed_at = ? "
                                      "WHERE result_id = ?"),
                       {QString::fromLatin1(DEFECT_DELETED), QString::fromLatin1(CHANGE_DELETE),
                        reason, operatorName, now(), defectId});
        QVariantMap after;
        after.insert(QStringLiteral("status"), QString::fromLatin1(DEFECT_DELETED));
        appendLog(defectId, imageId, QString::fromLatin1(CHANGE_DELETE), defectSnapshot(current),
                  after, reason, operatorName);
        tx.commit();
    }
    refreshDefectCount(imageId);
}

void Repository::restoreDefect(qint64 defectId, const QString& reason,
                               const QString& operatorName) {
    const QVariantMap current =
        db_.queryOne(QStringLiteral("SELECT * FROM defect_result WHERE result_id = ?"), {defectId});
    if (current.isEmpty())
        throw std::runtime_error(QStringLiteral("缺陷 %1 不存在").arg(defectId).toStdString());
    if (current.value(QStringLiteral("status")).toString() != QLatin1String(DEFECT_DELETED))
        throw std::runtime_error("该缺陷未被删除");
    const qint64 imageId = current.value(QStringLiteral("image_id")).toLongLong();

    {
        auto tx = db_.transaction();
        executeOrThrow(QStringLiteral("UPDATE defect_result SET status = ?, action_type = ?, "
                                      "reviewed_by = ?, reviewed_at = ? WHERE result_id = ?"),
                       {QString::fromLatin1(DEFECT_ACTIVE), QString::fromLatin1(CHANGE_RESTORE),
                        operatorName, now(), defectId});
        QVariantMap before;
        before.insert(QStringLiteral("status"), QString::fromLatin1(DEFECT_DELETED));
        QVariantMap after;
        after.insert(QStringLiteral("status"), QString::fromLatin1(DEFECT_ACTIVE));
        appendLog(defectId, imageId, QString::fromLatin1(CHANGE_RESTORE), before, after, reason,
                  operatorName);
        tx.commit();
    }
    refreshDefectCount(imageId);
}

QVector<QVariantMap> Repository::listDefects(qint64 imageId, bool includeDeleted) {
    QString sql = QStringLiteral("SELECT * FROM defect_result WHERE image_id = ?");
    if (!includeDeleted) sql += QStringLiteral(" AND status = 'ACTIVE'");
    sql += QStringLiteral(" ORDER BY confidence DESC, result_id");
    return db_.query(sql, {imageId});
}

QVariantMap Repository::getDefect(qint64 defectId) {
    return db_.queryOne(QStringLiteral("SELECT * FROM defect_result WHERE result_id = ?"),
                        {defectId});
}

int Repository::refreshDefectCount(qint64 imageId) {
    const int count =
        db_.scalar(QStringLiteral("SELECT COUNT(*) FROM defect_result "
                                  "WHERE image_id = ? AND status = ?"),
                   {imageId, QString::fromLatin1(DEFECT_ACTIVE)}, 0)
            .toInt();
    executeOrThrow(QStringLiteral("UPDATE image_record SET defect_count = ? WHERE image_id = ?"),
                   {count, imageId});
    return count;
}

void Repository::applyJudgements(qint64 /*imageId*/,
                                 const std::map<qint64, Judgement>& judgements) {
    // imageId 不用：定位靠 key（result_id）。保留形参只为与 Python 签名一致。
    auto tx = db_.transaction();
    for (const auto& entry : judgements) {
        // severity_level 与 is_over_limit 都可能是「未定级」⇒ 写 NULL。
        // 写 0 会被规则判据当成 0 级，直接影响质量等级建议。
        executeOrThrow(QStringLiteral("UPDATE defect_result SET severity_level = ?, "
                                      "is_over_limit = ? WHERE result_id = ?"),
                       {varOf(entry.second.severityLevel), varOf(entry.second.isOverLimit),
                        entry.first});
    }
    tx.commit();
}

JudgementResult Repository::judgeImage(qint64 imageId) {
    const QVariantMap image = getImage(imageId);
    if (image.isEmpty())
        throw std::runtime_error(QStringLiteral("影像 %1 不存在").arg(imageId).toStdString());

    JudgementResult result;
    result.defects = listDefects(imageId);

    // settings_id 可能为 NULL（没选评定配置）。没有配置就没有判据，
    // 此时所有缺陷都是「未定级」，等级建议走 suggestGrade 的空集分支。
    const std::optional<qint64> settingsId = optId(image.value(QStringLiteral("settings_id")));
    const std::vector<Rule> rules =
        settingsId.has_value() ? loadRuleStructs(*settingsId) : std::vector<Rule>();

    const std::optional<double> pixelSize = effectivePixelSizeMm(image);

    std::vector<Judgement> judgements;
    judgements.reserve(result.defects.size());
    const int count = int(std::count_if(result.defects.cbegin(),result.defects.cend(),[](const QVariantMap& row){
        return !pendingAnomaly(row.value(QStringLiteral("class_name")).toString());
    }));

    bool hasPending=false;
    for (QVariantMap& defect : result.defects) {
        if (pendingAnomaly(defect.value(QStringLiteral("class_name")).toString())) {
            hasPending=true;
            for (const auto* key : {"width_mm","height_mm","area_mm2","length_mm","severity_level","is_over_limit"})
                defect.insert(QLatin1String(key),QVariant());
            continue;
        }
        const DefectMetrics metrics =
            computeMetrics(defect.value(QStringLiteral("x_min")).toDouble(),
                           defect.value(QStringLiteral("y_min")).toDouble(),
                           defect.value(QStringLiteral("x_max")).toDouble(),
                           defect.value(QStringLiteral("y_max")).toDouble(), pixelSize);

        // 有效间距永远算得出来（DICOM 标签 > 缺省 0.0313，见
        // effectivePixelSizeMm），所以这四个字段有值；varOf 的空分支只是防御。
        defect.insert(QStringLiteral("width_mm"), varOf(metrics.widthMm));
        defect.insert(QStringLiteral("height_mm"), varOf(metrics.heightMm));
        defect.insert(QStringLiteral("area_mm2"), varOf(metrics.areaMm2));
        defect.insert(QStringLiteral("length_mm"), varOf(metrics.lengthMm));

        const Judgement judgement =
            evaluateDefect(metrics, rules, optId(defect.value(QStringLiteral("class_id"))), count);
        judgements.push_back(judgement);
        defect.insert(QStringLiteral("severity_level"), varOf(judgement.severityLevel));
        defect.insert(QStringLiteral("is_over_limit"), varOf(judgement.isOverLimit));
    }

    result.grade = hasPending ? QStringLiteral("待定") : suggestGrade(judgements);
    return result;
}

// ======================================================================
// 变更历史
// ======================================================================

QVector<QVariantMap> Repository::listChangelog(qint64 defectId) {
    return db_.query(QStringLiteral("SELECT * FROM defect_change_log WHERE result_id = ? "
                                    "ORDER BY log_id DESC"),
                     {defectId});
}

QVector<QVariantMap> Repository::listImageChangelog(qint64 imageId) {
    return db_.query(QStringLiteral("SELECT * FROM defect_change_log WHERE image_id = ? "
                                    "ORDER BY log_id DESC"),
                     {imageId});
}

void Repository::appendLog(qint64 defectId, qint64 imageId, const QString& changeType,
                           const QVariantMap& before, const QVariantMap& after,
                           const QString& reason, const QString& operatorName) {
    // ⚠️ defect_change_log 是只追加表（schema.sql 里有阻断 UPDATE/DELETE 的触发器）。
    // 这里**只 INSERT**，任何地方都不该对它发 UPDATE / DELETE。
    executeOrThrow(QStringLiteral(
                       "INSERT INTO defect_change_log(result_id, image_id, change_type, "
                       "before_json, after_json, operator, reason, created_at) "
                       "VALUES(?,?,?,?,?,?,?,?)"),
                   {defectId, imageId, changeType, jsonOrNull(before), jsonOrNull(after),
                    operatorName, reason, now()});
}

// ======================================================================
// 区域 / 测量
// ======================================================================

QVector<QVariantMap> Repository::listRegions(qint64 imageId) {
    return db_.query(
        QStringLiteral("SELECT * FROM weld_region WHERE image_id = ? ORDER BY region_id"),
        {imageId});
}

qint64 Repository::saveRegion(qint64 imageId, const QString& regionType, const DefectBox& box,
                              std::optional<double> iqiSpacingMm, std::optional<int> iqiPixels) {
    return insertOrThrow(QStringLiteral("INSERT INTO weld_region(image_id, region_type, x_min, "
                                        "y_min, x_max, y_max, iqi_spacing_mm, iqi_pixels) "
                                        "VALUES(?,?,?,?,?,?,?,?)"),
                        {imageId, regionType, box.xMin, box.yMin, box.xMax, box.yMax,
                         varOf(iqiSpacingMm), varOf(iqiPixels)});
}

void Repository::deleteRegion(qint64 regionId) {
    executeOrThrow(QStringLiteral("DELETE FROM weld_region WHERE region_id = ?"), {regionId});
}

double Repository::calibrateFromIqi(qint64 imageId) {
    const QVector<QVariantMap> regions = listRegions(imageId);
    for (const QVariantMap& region : regions) {
        if (region.value(QStringLiteral("region_type")).toString() != QLatin1String(REGION_IQI))
            continue;
        // 两个值都得有才算得出比例；缺一个就跳过（Python 的
        // `if r["iqi_spacing_mm"] and r["iqi_pixels"]`，0 也算缺）。
        const double spacing = region.value(QStringLiteral("iqi_spacing_mm")).toDouble();
        const int pixels = region.value(QStringLiteral("iqi_pixels")).toInt();
        if (spacing == 0.0 || pixels == 0) continue;
        return spacing / double(pixels);
    }
    throw std::runtime_error("没有可用的像质计区域（需填像质计间距与像素数）");
}

QVector<QVariantMap> Repository::listMeasurements(qint64 imageId) {
    return db_.query(
        QStringLiteral("SELECT * FROM measurement WHERE image_id = ? ORDER BY measure_id DESC"),
        {imageId});
}

qint64 Repository::saveMeasurement(qint64 imageId, const QString& measureType,
                                   const DefectBox& box, const QString& remark) {
    const double width = box.xMax - box.xMin;
    const double height = box.yMax - box.yMin;
    const double pixelLength = std::sqrt(width * width + height * height);

    double angle = 0.0;
    if (width != 0.0 || height != 0.0)
        angle = std::atan2(height, width) * 180.0 / 3.14159265358979323846;

    const QVariantMap image = getImage(imageId);
    const std::optional<double> scale = effectivePixelSizeMm(image);

    // ⚠️ effectivePixelSizeMm 永远给一个正间距（DICOM 标签或设备缺省 0.0313），
    // 所以 real_length_mm / real_area_mm2 总有值；varOf 的空分支只是防御。
    QVariant realLength;
    QVariant realArea;
    if (scale.has_value() && *scale > 0.0) {
        realLength = roundTo(pixelLength * *scale, 3);
        realArea = roundTo(width * height * *scale * *scale, 3);
    }

    return insertOrThrow(QStringLiteral("INSERT INTO measurement(image_id, measure_type, x_min, "
                                        "y_min, x_max, y_max, pixel_length, real_length_mm, "
                                        "real_area_mm2, angle_deg, remark) "
                                        "VALUES(?,?,?,?,?,?,?,?,?,?,?)"),
                        {imageId, measureType, box.xMin, box.yMin, box.xMax, box.yMax,
                         roundTo(pixelLength, 4), realLength, realArea, roundTo(angle, 2), remark});
}

void Repository::deleteMeasurement(qint64 measureId) {
    executeOrThrow(QStringLiteral("DELETE FROM measurement WHERE measure_id = ?"), {measureId});
}

// ======================================================================
// 文件搬运
// ======================================================================

StoredFile Repository::storeOriginal(const QString& source) {
    const QFileInfo info(source);
    QString suffix = info.suffix().toLower();
    if (!suffix.isEmpty()) suffix.prepend(QLatin1Char('.'));

    // 文件名用 uuid 而不是原名：同一目录下两个「a.tif」不能互相覆盖。
    const QString name = uuidHex() + suffix;
    const QString target = imagesDir_ + QLatin1Char('/') + name;

    if (!QFile::copy(source, target)) {
        throw std::runtime_error(
            QStringLiteral("复制原图失败：%1 → %2").arg(source, target).toStdString());
    }
    return {QString::fromLatin1(SUBDIR_IMAGES) + QLatin1Char('/') + name,
            QFileInfo(target).size()};
}

QString Repository::storePreview(qint64 imageId, const QImage& image, int quality) {
    // 文件名固定用 image_id 的 8 位零填充：同一张图重复存就是覆盖，
    // 不留一堆 -1/-2 的历史文件。
    const QString name = QStringLiteral("%1.jpg").arg(imageId, 8, 10, QLatin1Char('0'));
    const QString target = previewsDir_ + QLatin1Char('/') + name;

    // ⚠️ 必须先转成 24 位 RGB：QImage 里可能还带着 alpha / 16 位灰度，
    //    直接存 JPEG 会被 QImageWriter 拒掉或悄悄转 32 位（体积翻倍）。
    const QImage rgb = image.convertToFormat(QImage::Format_RGB888);

    // 降质循环：每档 -10，最低到 PREVIEW_MIN_QUALITY；体积达标就提前收工。
    // 大图（如 5000×2500 的射线片）按原质量存出来的 JPEG 能到十几 MB，
    // 列表页滚动会明显卡顿。
    //
    // 用 QImageWriter 而不是 QImage::save，是为了开 optimize（Pillow 里
    // 的 optimize=True）：会多扫一遍 Huffman 表，体积小 5%~10%。
    const auto encode = [&rgb](QByteArray& out, int level) {
        QBuffer buffer(&out);
        if (!buffer.open(QIODevice::WriteOnly)) return false;
        QImageWriter writer(&buffer, QByteArrayLiteral("JPEG"));
        writer.setQuality(level);
        writer.setOptimizedWrite(true);
        return writer.write(rgb);
    };

    QByteArray payload;
    for (int level = quality; level >= PREVIEW_MIN_QUALITY; level -= PREVIEW_QUALITY_STEP) {
        if (!encode(payload, level))
            throw std::runtime_error(QStringLiteral("展示图编码失败（quality=%1）").arg(level)
                                         .toStdString());
        if (payload.size() <= PREVIEW_MAX_BYTES) break;
    }
    if (payload.isEmpty()) {
        // quality 一开始就低于下限：循环一次都没跑，补一次最低档，
        // 免得写出 0 字节文件（界面上就是「预览加载失败」）。
        if (!encode(payload, PREVIEW_MIN_QUALITY))
            throw std::runtime_error("展示图编码失败。");
    }

    QFile file(target);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        file.write(payload) != payload.size()) {
        file.close();
        throw std::runtime_error(QStringLiteral("展示图写入失败：%1").arg(target).toStdString());
    }
    file.close();

    return QString::fromLatin1(SUBDIR_PREVIEWS) + QLatin1Char('/') + name;
}

}  // namespace weld