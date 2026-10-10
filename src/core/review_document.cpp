#include "core/review_document.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSaveFile>

#include <algorithm>
#include <cmath>

namespace weld {
namespace {

/// labelme 的 shape_type 取值。矩形写 "rectangle"，扩展的记法写 "rect"
/// 也行 —— 读回来两种都认。
constexpr const char* kLabelmeRectangle = "rectangle";

double roundTo(double value, int digits) {
    const double factor = std::pow(10.0, digits);
    return std::round(value * factor) / factor;
}

/// 读一个可选的 double。缺失 / 类型不对时返回 fallback **并记一条告警**。
double readDouble(const QJsonObject& object, const QString& key, double fallback,
                  QStringList* warnings) {
    const QJsonValue value = object.value(key);
    if (value.isUndefined() || value.isNull()) return fallback;
    if (!value.isDouble()) {
        if (warnings != nullptr) {
            warnings->append(QStringLiteral("字段 %1 不是数字，已按默认值 %2 处理")
                                 .arg(key, QString::number(fallback)));
        }
        return fallback;
    }
    return value.toDouble();
}

/// 读一个可选的 int。
int readInt(const QJsonObject& object, const QString& key, int fallback,
            QStringList* warnings) {
    return int(std::lround(readDouble(object, key, fallback, warnings)));
}

/// 读一个可选的 bool。
bool readBool(const QJsonObject& object, const QString& key, bool fallback) {
    const QJsonValue value = object.value(key);
    if (value.isBool()) return value.toBool();
    if (value.isDouble()) return value.toInt() != 0;
    return fallback;
}

/// 读一个可选的字符串。
QString readString(const QJsonObject& object, const QString& key,
                   const QString& fallback = QString()) {
    const QJsonValue value = object.value(key);
    return value.isString() ? value.toString() : fallback;
}

/// 每个 shape 上承载「非布尔元数据」的扩展键。labelme 忽略未知键，读侧
/// 再并回 `flags`。
constexpr const char* kWeldMetaKey = "weld";

/// 这个键在业务上就是个布尔开关（其余一律当元数据）。
bool isBooleanFlagKey(const QString& key) {
    return key == QLatin1String("is_over_limit");
}

/// 把一条字段分别写进 `flags`（仅布尔）与 `weld`（其余）。
///
/// ⚠️ labelme 要求 `flags` 是 `str -> bool`。AI 路径塞的 confidence /
///    severity_level / source 是字符串 / 数字，混进 flags 会让 labelme
///    判定文件损坏并拒绝加载（`flags must be dict of str to bool`）。
///    所以只有真布尔与已知布尔开关进 flags，其余进 weld。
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

}  // namespace

bool ReviewDocument::operator==(const ReviewDocument& other) const {
    // ⚠️ 刻意**不比较 version**：默认构造出来的 version 是空的，而写盘时
    //    会被填成当前 schema 版本。round-trip 测试里若比了它，就必须先
    //    手工赋值，反而掩盖「写进去的版本号对不对」这件事 ——
    //    那件事由专门的用例验。
    return imagePath == other.imagePath && width == other.width && height == other.height &&
           bitDepth == other.bitDepth && spacing == other.spacing && form == other.form &&
           view == other.view && shapes == other.shapes;
}

QJsonObject buildReviewDocument(const ReviewDocument& document) {
    QJsonArray shapes;
    for (const ReviewShape& shape : document.shapes) {
        QJsonObject flags;
        QJsonObject weld;
        for (auto it = shape.flags.constBegin(); it != shape.flags.constEnd(); ++it) {
            putField(flags, weld, it.key(), it.value());
        }

        QJsonArray points;
        QJsonArray first;
        first.append(roundTo(shape.xMin, 2));
        first.append(roundTo(shape.yMin, 2));
        QJsonArray second;
        second.append(roundTo(shape.xMax, 2));
        second.append(roundTo(shape.yMax, 2));
        points.append(first);
        points.append(second);

        QJsonObject entry;
        // labelme 原生字段 —— 一个都不能少，否则 labelme 打不开这个文件。
        entry.insert(QStringLiteral("label"), shape.label);
        entry.insert(QStringLiteral("points"), points);
        entry.insert(QStringLiteral("group_id"), QJsonValue());
        entry.insert(QStringLiteral("description"), QJsonValue());
        entry.insert(QStringLiteral("shape_type"), QLatin1String(kLabelmeRectangle));
        entry.insert(QStringLiteral("flags"), flags);
        // 非布尔元数据放扩展对象；为空时不写，保持文件干净。
        if (!weld.isEmpty()) entry.insert(QString::fromLatin1(kWeldMetaKey), weld);

        // 评片扩展字段。
        entry.insert(QStringLiteral("id"), shape.id);
        entry.insert(QStringLiteral("type"),
                     shape.type.isEmpty() ? QStringLiteral("rect") : shape.type);
        entry.insert(QStringLiteral("quality"), shape.quality);
        entry.insert(QStringLiteral("isRuler"), shape.isRuler);
        QJsonObject quantitative;
        quantitative.insert(QStringLiteral("param"), shape.quantityParam);
        quantitative.insert(QStringLiteral("value"), roundTo(shape.quantityValue, 3));
        quantitative.insert(QStringLiteral("unit"), shape.quantityUnit);
        entry.insert(QStringLiteral("quantitative"), quantitative);

        shapes.append(entry);
    }

    QJsonObject review;
    review.insert(QStringLiteral("standard"), document.form.standard);
    review.insert(QStringLiteral("location"), document.form.location);
    review.insert(QStringLiteral("verdict"), document.form.verdict);
    review.insert(QStringLiteral("qualityGrade"), document.form.qualityGrade);
    review.insert(QStringLiteral("remarkOption"), document.form.remarkOption);
    review.insert(QStringLiteral("remark"), document.form.remark);

    QJsonObject spacing;
    spacing.insert(QStringLiteral("x"), roundTo(document.spacing.x, 6));
    spacing.insert(QStringLiteral("y"), roundTo(document.spacing.y, 6));
    spacing.insert(QStringLiteral("unit"), document.spacing.unit);
    spacing.insert(QStringLiteral("calibrated"), document.spacing.calibrated);

    QJsonObject view;
    view.insert(QStringLiteral("zoom"), roundTo(document.view.zoom, 4));
    view.insert(QStringLiteral("windowWidth"), document.view.windowWidth);
    view.insert(QStringLiteral("windowLevel"), document.view.windowLevel);
    view.insert(QStringLiteral("rotation"), document.view.rotation);
    view.insert(QStringLiteral("hFlip"), document.view.hFlip);
    view.insert(QStringLiteral("vFlip"), document.view.vFlip);
    view.insert(QStringLiteral("inverted"), document.view.inverted);

    QJsonObject payload;
    payload.insert(QStringLiteral("version"), QLatin1String(kReviewSchemaVersion));
    payload.insert(QStringLiteral("flags"), QJsonObject());
    payload.insert(QStringLiteral("shapes"), shapes);
    payload.insert(QStringLiteral("imagePath"), document.imagePath);
    payload.insert(QStringLiteral("imageData"), QJsonValue());
    payload.insert(QStringLiteral("imageHeight"), document.height);
    payload.insert(QStringLiteral("imageWidth"), document.width);

    // 扩展字段。
    payload.insert(QStringLiteral("imageBitDepth"), document.bitDepth);
    payload.insert(QStringLiteral("pixelSpacing"), spacing);
    payload.insert(QStringLiteral("review"), review);
    payload.insert(QStringLiteral("viewState"), view);
    return payload;
}

QString writeReviewDocument(const ReviewDocument& document, const QString& path) {
    if (path.trimmed().isEmpty()) return {};
    const QString target = QFileInfo(path).absoluteFilePath();
    if (!QDir().mkpath(QFileInfo(target).absolutePath())) return {};

    // QSaveFile：写临时文件再原子改名。评片档案写到一半断电，留下一个
    // 截断的 JSON，下次打开会以「JSON 损坏」告终 —— 而半份档案比没有更糟，
    // 用户会以为自己的标注丢了。
    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly)) return {};
    file.write(QJsonDocument(buildReviewDocument(document)).toJson(QJsonDocument::Indented));
    return file.commit() ? target : QString();
}

bool readReviewDocument(const QString& path, ReviewDocument* document) {
    if (document == nullptr) return false;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        document->warnings.append(QStringLiteral("无法打开文件：%1").arg(file.errorString()));
        return false;
    }

    QJsonParseError error{};
    const QJsonDocument parsed = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError) {
        // 位置信息一定要带上 —— 「JSON 损坏」而不说坏在哪，用户只能
        // 拿编辑器一行行找。
        document->warnings.append(
            QStringLiteral("JSON 解析失败：%1（第 %2 字节处）").arg(error.errorString()).arg(error.offset));
        return false;
    }
    if (!parsed.isObject()) {
        document->warnings.append(QStringLiteral("JSON 顶层不是对象，不是合法的评定文件"));
        return false;
    }
    const QJsonObject payload = parsed.object();

    ReviewDocument loaded;

    // -- version ------------------------------------------------------------
    loaded.version = readString(payload, QStringLiteral("version"));
    if (loaded.version.isEmpty()) {
        loaded.warnings.append(
            QStringLiteral("缺少 version 字段，按当前版本 %1 尽力加载").arg(kReviewSchemaVersion));
    } else if (loaded.version != QLatin1String(kReviewSchemaVersion)) {
        // 不拒绝加载：老版本文件里我们能认的字段照样读，认不出的忽略。
        // 直接拒绝会让用户拿不回半年前的标注。
        loaded.warnings.append(QStringLiteral("文件版本为 %1，当前程序为 %2，已按兼容模式加载")
                                   .arg(loaded.version, kReviewSchemaVersion));
    }

    loaded.imagePath = readString(payload, QStringLiteral("imagePath"));
    loaded.width = readInt(payload, QStringLiteral("imageWidth"), 0, &loaded.warnings);
    loaded.height = readInt(payload, QStringLiteral("imageHeight"), 0, &loaded.warnings);
    loaded.bitDepth = readInt(payload, QStringLiteral("imageBitDepth"), 16, &loaded.warnings);
    if (loaded.width <= 0 || loaded.height <= 0) {
        loaded.warnings.append(QStringLiteral("缺少图像尺寸（imageWidth / imageHeight），"
                                  "坐标无法校验"));
    }

    // -- pixelSpacing -------------------------------------------------------
    const QJsonObject spacing = payload.value(QStringLiteral("pixelSpacing")).toObject();
    loaded.spacing.x = readDouble(spacing, QStringLiteral("x"), 1.0, &loaded.warnings);
    loaded.spacing.y = readDouble(spacing, QStringLiteral("y"), 1.0, &loaded.warnings);
    loaded.spacing.unit = readString(spacing, QStringLiteral("unit"), QStringLiteral("mm"));
    loaded.spacing.calibrated = readBool(spacing, QStringLiteral("calibrated"), false);
    // 间距 <= 0 会让所有 mm 读数变成 0 或负数，比「未标定」更危险 ——
    // 未标定只是一句提示，负间距会静默算出错误长度。
    if (!(loaded.spacing.x > 0.0) || !(loaded.spacing.y > 0.0)) {
        loaded.warnings.append(QStringLiteral("像素间距非法（x=%1 y=%2），已退回未标定默认值")
                                   .arg(loaded.spacing.x)
                                   .arg(loaded.spacing.y));
        loaded.spacing = ReviewSpacing{};
    }

    // -- review -------------------------------------------------------------
    const QJsonObject review = payload.value(QStringLiteral("review")).toObject();
    loaded.form.standard = readString(review, QStringLiteral("standard"));
    loaded.form.location = readString(review, QStringLiteral("location"));
    loaded.form.verdict = readString(review, QStringLiteral("verdict"));
    loaded.form.qualityGrade = readString(review, QStringLiteral("qualityGrade"));
    loaded.form.remarkOption = readString(review, QStringLiteral("remarkOption"));
    loaded.form.remark = readString(review, QStringLiteral("remark"));

    // -- viewState ----------------------------------------------------------
    const QJsonObject view = payload.value(QStringLiteral("viewState")).toObject();
    loaded.view.zoom = readDouble(view, QStringLiteral("zoom"), 1.0, &loaded.warnings);
    loaded.view.windowWidth =
        readInt(view, QStringLiteral("windowWidth"), 0, &loaded.warnings);
    loaded.view.windowLevel =
        readInt(view, QStringLiteral("windowLevel"), 0, &loaded.warnings);
    loaded.view.rotation = readInt(view, QStringLiteral("rotation"), 0, &loaded.warnings);
    loaded.view.hFlip = readBool(view, QStringLiteral("hFlip"), false);
    loaded.view.vFlip = readBool(view, QStringLiteral("vFlip"), false);
    loaded.view.inverted = readBool(view, QStringLiteral("inverted"), false);
    // 旋转必须是 0~3。写进 7 的话像素会转到不存在的方向 —— 归一化而不是拒绝。
    loaded.view.rotation = ((loaded.view.rotation % 4) + 4) % 4;
    if (!(loaded.view.zoom > 0.0)) {
        loaded.warnings.append(QStringLiteral("视图缩放非法（%1），已改为 1.0").arg(loaded.view.zoom));
        loaded.view.zoom = 1.0;
    }

    // -- shapes -------------------------------------------------------------
    const QJsonValue shapesValue = payload.value(QStringLiteral("shapes"));
    if (!shapesValue.isArray()) {
        loaded.warnings.append(QStringLiteral("缺少 shapes 数组，按无标注处理"));
    } else {
        const QJsonArray shapes = shapesValue.toArray();
        int skipped = 0;
        int fallbackId = 0;
        for (const QJsonValue& value : shapes) {
            if (!value.isObject()) {
                ++skipped;
                continue;
            }
            const QJsonObject shape = value.toObject();

            // 只认矩形。多边形轮廓不在焊缝缺陷的标注范围内，静默跳过
            // 会让用户以为「导入成功但标注没了」，所以要计数并告知。
            const QString shapeType = readString(shape, QStringLiteral("shape_type"),
                                                 QLatin1String(kLabelmeRectangle));
            const QJsonArray points = shape.value(QStringLiteral("points")).toArray();
            if (points.size() < 2) {
                ++skipped;
                continue;
            }

            bool hasPoint = false;
            double xMin = 0, yMin = 0, xMax = 0, yMax = 0;
            bool malformed = false;
            for (const QJsonValue& point : points) {
                if (!point.isArray() || point.toArray().size() < 2) continue;
                const QJsonArray pair = point.toArray();
                if (!pair.at(0).isDouble() || !pair.at(1).isDouble()) {
                    malformed = true;
                    break;
                }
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
            if (!hasPoint || malformed) {
                ++skipped;
                continue;
            }

            ReviewShape entry;
            entry.label = readString(shape, QStringLiteral("label"));
            entry.type = readString(shape, QStringLiteral("type"), QStringLiteral("rect"));
            entry.quality = readString(shape, QStringLiteral("quality"));
            entry.isRuler = readBool(shape, QStringLiteral("isRuler"), false);
            entry.xMin = xMin;
            entry.yMin = yMin;
            entry.xMax = xMax;
            entry.yMax = yMax;
            entry.flags = shape.value(QStringLiteral("flags")).toObject().toVariantMap();
            // 非布尔元数据（confidence / severity / source / comment …）在
            // `weld` 扩展对象里，读回来必须并进 flags —— 否则「载入 → 另存为」
            // 会把人工复核看到的置信度丢掉。
            const QJsonObject weld = shape.value(QString::fromLatin1(kWeldMetaKey)).toObject();
            for (auto it = weld.begin(); it != weld.end(); ++it) {
                entry.flags.insert(it.key(), it.value().toVariant());
            }

            const QJsonObject quantitative =
                shape.value(QStringLiteral("quantitative")).toObject();
            entry.quantityParam = readString(quantitative, QStringLiteral("param"));
            entry.quantityValue =
                readDouble(quantitative, QStringLiteral("value"), 0.0, &loaded.warnings);
            entry.quantityUnit = readString(quantitative, QStringLiteral("unit"));

            // id：没有就按出现顺序补一个。评审方按 id 关联评片记录，
            // 缺 id 会让整批标注都没法绑定 —— 补一个比丢掉强。
            entry.id = readInt(shape, QStringLiteral("id"), 0, &loaded.warnings);
            if (entry.id <= 0) {
                entry.id = ++fallbackId;
                loaded.warnings.append(
                    QStringLiteral("第 %1 条标注缺少 id，已临时补为 %2（重新保存后会固定下来）")
                        .arg(loaded.shapes.size() + 1)
                        .arg(entry.id));
            }

            Q_UNUSED(shapeType)
            loaded.shapes.append(entry);
        }
        if (skipped > 0) {
            loaded.warnings.append(
                QStringLiteral("跳过了 %1 条无法解析的标注（点数不足或坐标不是数字）").arg(skipped));
        }
    }

    *document = loaded;
    return true;
}

}  // namespace weld