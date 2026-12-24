#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

namespace weld {

inline constexpr const char* kLabelmeVersion = "5.5.0";

inline constexpr const char* kShapeRectangle = "rectangle";
inline constexpr const char* kShapePolygon = "polygon";

struct LabelmeShape {
    QString label;
    double xMin = 0.0;
    double yMin = 0.0;
    double xMax = 0.0;
    double yMax = 0.0;
    QVariantMap flags;
    QString shapeType;
    int index = 0;
};

// 把缺陷列表打包成 labelme JSON 结构
QJsonObject buildLabelme(const QString& imagePath, int width, int height,
                         const QVector<QVariantMap>& defects, bool includeDeleted = false);

// 写出 labelme JSON（UTF-8，不转义中文），返回写到的路径
QString writeLabelme(const QJsonObject& payload, const QString& path);

// 读 labelme JSON，返回归一化后的矩形列表
QVector<LabelmeShape> readLabelme(const QString& path);

}