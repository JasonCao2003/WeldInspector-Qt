#include "core/labelme_json.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>
#include <cmath>

namespace weld {
namespace {

/// 四舍五入到 n 位小数。
double roundTo(double value, int digits) {
    const double factor = std::pow(10.0, digits);
    return std::round(value * factor) / factor;
}

/// 每个 shape 上承载「非布尔元数据」的扩展键。labelme 忽略未知键，我们
/// 自己的 `readLabelme` 把它并回 `flags`。
constexpr const char* kWeldMetaKey = "weld";

/// 这个键在业务上就是个布尔开关（其余一律当元数据）。
bool isBooleanFlagKey(const QString& key) {
    return key == QLatin1String("is_over_limit");
}

/// 把一条字段分别写进 `flags`（仅布尔）与 `weld`（其余）。
///
/// ⚠️ labelme 对 `flags` 的类型要求是 `str -> bool`，写进字符串 / 数字
///    会让它拒绝加载整份文件：`flags must be dict of str to bool`。
///    所以**只有**真布尔与已知的布尔开关进 flags，其余全部挪进 weld。
void putField(QJsonObject& flags, QJsonObject& weld, const QString& key,
              const QVariant& value) {
    if (!value.isValid() || value.isNull() || key.isEmpty()) return;
    if (isBooleanFlagKey(key)) {
        flags.insert(key, value.toBool());
        return;
    }
    if (value.typeId() == qMetaTypeId<double>() || value.typeId() == qMetaTypeId<float>())
        weld.insert(key, value.toDouble());
    else if (value.typeId() == qMetaTypeId<int>() || value.typeId() == qMetaTypeId<qint64>())
        weld.insert(key, value.toInt());
    else if (value.typeId() == qMetaTypeId<bool>())
        flags.insert(key, value.toBool());
    else
        weld.insert(key, value.toString());
}

/// 读 shape 时把 `weld` 扩展对象并回 `flags`（读侧的回填）。
QVariantMap mergedFlags(const QJsonObject& shape) {
    QVariantMap flags = shape.value(QStringLiteral("flags")).toObject().toVariantMap();
    const QJsonObject weld = shape.value(QString::fromLatin1(kWeldMetaKey)).toObject();
    for (auto it = weld.begin(); it != weld.end(); ++it) {
        flags.insert(it.key(), it.value().toVariant());
    }
    return flags;
}

}  // namespace

QJsonObject buildLabelme(const QString& imagePath, int width, int height,
                         const QVector<QVariantMap>& defects, bool includeDeleted) {
    QJsonArray shapes;
    for (const QVariantMap& defect : defects) {
        const QString status = defect.value(QStringLiteral("status")).toString();
        if (!includeDeleted && !status.isEmpty() && status != QStringLiteral("ACTIVE"))
            continue;

        QJsonObject flags;
        QJsonObject weld;
        putField(flags, weld, QStringLiteral("confidence"),
                 roundTo(defect.value(QStringLiteral("confidence")).toDouble(), 4));
        putField(flags, weld, QStringLiteral("severity_level"),
                 defect.value(QStringLiteral("severity_level")));
        putField(flags, weld, QStringLiteral("is_over_limit"),
                 defect.value(QStringLiteral("is_over_limit")));
        putField(flags, weld, QStringLiteral("source"),
                 defect.value(QStringLiteral("source")));
        putField(flags, weld, QStringLiteral("length_mm"),
                 defect.value(QStringLiteral("length_mm")));
        putField(flags, weld, QStringLiteral("area_mm2"),
                 defect.value(QStringLiteral("area_mm2")));
        putField(flags, weld, QStringLiteral("result_id"),
                 defect.value(QStringLiteral("result_id")));
        putField(flags, weld, QStringLiteral("comment"),
                 defect.value(QStringLiteral("comment")));

        QJsonArray points;
        QJsonArray p1;
        p1.append(roundTo(defect.value(QStringLiteral("x_min")).toDouble(), 2));
        p1.append(roundTo(defect.value(QStringLiteral("y_min")).toDouble(), 2));
        QJsonArray p2;
        p2.append(roundTo(defect.value(QStringLiteral("x_max")).toDouble(), 2));
        p2.append(roundTo(defect.value(QStringLiteral("y_max")).toDouble(), 2));
        points.append(p1);
        points.append(p2);

        QJsonObject shape;
        shape.insert(QStringLiteral("label"),
                     defect.value(QStringLiteral("class_name")).toString());
        shape.insert(QStringLiteral("points"), points);
        shape.insert(QStringLiteral("group_id"), QJsonValue());
        shape.insert(QStringLiteral("description"), QJsonValue());
        shape.insert(QStringLiteral("shape_type"), QLatin1String(kShapeRectangle));
        shape.insert(QStringLiteral("flags"), flags);
        // 非布尔元数据放扩展对象；为空时不写，保持文件干净。
        if (!weld.isEmpty()) shape.insert(QString::fromLatin1(kWeldMetaKey), weld);
        shapes.append(shape);
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("version"), QLatin1String(kLabelmeVersion));
    payload.insert(QStringLiteral("flags"), QJsonObject());
    payload.insert(QStringLiteral("shapes"), shapes);
    payload.insert(QStringLiteral("imagePath"), imagePath);
    payload.insert(QStringLiteral("imageData"), QJsonValue());  // base64 由 labelme 自己补
    payload.insert(QStringLiteral("imageHeight"), height);
    payload.insert(QStringLiteral("imageWidth"), width);
    return payload;
}

QString writeLabelme(const QJsonObject& payload, const QString& path) {
    const QString target = QFileInfo(path).absoluteFilePath();
    QDir().mkpath(QFileInfo(target).absolutePath());
    // QSaveFile：写临时文件再原子改名，中途失败不会留下半个 JSON。
    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return {};
    file.write(QJsonDocument(payload).toJson(QJsonDocument::Indented));
    return file.commit() ? target : QString();
}

QVector<LabelmeShape> readLabelme(const QString& path) {
    QVector<LabelmeShape> results;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return results;

    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) return results;

    const QJsonArray shapes = doc.object().value(QStringLiteral("shapes")).toArray();
    for (int index = 0; index < shapes.size(); ++index) {
        if (!shapes.at(index).isObject()) continue;
        const QJsonObject shape = shapes.at(index).toObject();

        const QJsonArray points = shape.value(QStringLiteral("points")).toArray();
        if (points.size() < 2) continue;

        // 取所有点的包围盒：既兼容标准 rectangle（两个角点），
        // 也兼容退化 polygon（多顶点）。
        bool hasPoint = false;
        double xMin = 0, yMin = 0, xMax = 0, yMax = 0;
        for (const QJsonValue& value : points) {
            if (!value.isArray() || value.toArray().size() < 2) continue;
            const QJsonArray pair = value.toArray();
            const double x = pair.at(0).toDouble();
            const double y = pair.at(1).toDouble();
            if (!hasPoint) {
                xMin = xMax = x;
                yMin = yMax = y;
                hasPoint = true;
                continue;
            }
            xMin = std::min(xMin, x);
            xMax = std::max(xMax, x);
            yMin = std::min(yMin, y);
            yMax = std::max(yMax, y);
        }
        if (!hasPoint) continue;

        LabelmeShape entry;
        entry.label = shape.value(QStringLiteral("label")).toString();
        entry.xMin = xMin;
        entry.yMin = yMin;
        entry.xMax = xMax;
        entry.yMax = yMax;
        entry.flags = mergedFlags(shape);
        entry.shapeType = shape.value(QStringLiteral("shape_type"))
                              .toString(QString::fromLatin1(kShapeRectangle));
        entry.index = index;
        results.append(entry);
    }
    return results;
}

}  // namespace weld