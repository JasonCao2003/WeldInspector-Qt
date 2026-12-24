#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

namespace weld {

struct ReviewSpacing {
    double x = 1.0;
    double y = 1.0;
    QString unit = QStringLiteral("mm");
    bool calibrated = false;

    bool operator==(const ReviewSpacing& other) const {
        return x == other.x && y == other.y && unit == other.unit &&
               calibrated == other.calibrated;
    }
};

struct ReviewForm {
    QString standard;
    QString location;
    QString verdict;
    QString qualityGrade;
    QString remarkOption;
    QString remark;

    bool isEmpty() const {
        return standard.isEmpty() && location.isEmpty() && verdict.isEmpty() &&
               qualityGrade.isEmpty() && remarkOption.isEmpty() && remark.isEmpty();
    }
    bool operator==(const ReviewForm& other) const {
        return standard == other.standard && location == other.location &&
               verdict == other.verdict && qualityGrade == other.qualityGrade &&
               remarkOption == other.remarkOption && remark == other.remark;
    }
};

struct ReviewViewState {
    double zoom = 1.0;
    int windowWidth = 0;
    int windowLevel = 0;
    int rotation = 0;
    bool hFlip = false;
    bool vFlip = false;
    bool inverted = false;

    bool operator==(const ReviewViewState& other) const {
        return zoom == other.zoom && windowWidth == other.windowWidth &&
               windowLevel == other.windowLevel && rotation == other.rotation &&
               hFlip == other.hFlip && vFlip == other.vFlip && inverted == other.inverted;
    }
};

struct ReviewShape {
    int id = 0;
    QString type = QStringLiteral("rect");
    QString label;
    QString quality;
    bool isRuler = false;
    double xMin = 0.0;
    double yMin = 0.0;
    double xMax = 0.0;
    double yMax = 0.0;

    QString quantityParam;
    double quantityValue = 0.0;
    QString quantityUnit;

    QVariantMap flags;

    bool hasQuantity() const {
        return !quantityParam.isEmpty() && !quantityUnit.isEmpty() && quantityValue > 0.0;
    }
    bool operator==(const ReviewShape& other) const {
        return id == other.id && type == other.type && label == other.label &&
               quality == other.quality && isRuler == other.isRuler && xMin == other.xMin &&
               yMin == other.yMin && xMax == other.xMax && yMax == other.yMax &&
               quantityParam == other.quantityParam && quantityValue == other.quantityValue &&
               quantityUnit == other.quantityUnit && flags == other.flags;
    }
};

struct ReviewDocument {
    QString version;
    QString imagePath;
    int width = 0;
    int height = 0;
    int bitDepth = 16;
    ReviewSpacing spacing;
    ReviewForm form;
    ReviewViewState view;
    QVector<ReviewShape> shapes;

    QStringList warnings;

    // 逐字段相等（用于 round-trip 单测）
    bool operator==(const ReviewDocument& other) const;
};

inline constexpr const char* kReviewSchemaVersion = "1.0";

// 打包成 JSON
QJsonObject buildReviewDocument(const ReviewDocument& document);

// 写出 JSON（UTF-8，不转义中文）
QString writeReviewDocument(const ReviewDocument& document, const QString& path);

// 读入 JSON
bool readReviewDocument(const QString& path, ReviewDocument* document);

}