// labelme 格式的导入 / 导出 —— 对应 Python 版 weldinspector/core/labelme_json.py。
//
// 坐标系约定：labelme 的 points 是**原图像素**坐标，本项目的检测框也已经是
// 原图坐标，所以转换 1:1，不需要缩放。
//
// ⚠️ shape_type 取值为 polygon/rectangle/circle/line/point/linestrip。
//    检测框是轴对齐矩形，统一写 rectangle、给两个角点。
#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

namespace weld {

/// 写进 JSON 的 labelme schema 版本（labelme 5.x 读它只做展示）。
inline constexpr const char* kLabelmeVersion = "5.5.0";

inline constexpr const char* kShapeRectangle = "rectangle";
inline constexpr const char* kShapePolygon = "polygon";

/// 从 labelme 读回的一条矩形。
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

/// 把缺陷列表打包成 labelme JSON 结构。
///
/// 每条缺陷的类别、置信度、严重度、超标、来源都会保留，**但不再一股脑塞进
/// `flags`**：
///   * `flags` 只有真正的布尔开关（如 `is_over_limit`）—— labelme 要求
///     它是 `str -> bool`，混入 confidence / source 会被判定为损坏文件，
///     直接拒绝加载（`flags must be dict of str to bool`）。
///   * 其余元数据放进每个 shape 的扩展对象 `weld`，labelme 忽略未知键，
///     我们自己的 `readLabelme` 再把它并回 `flags`。
QJsonObject buildLabelme(const QString& imagePath, int width, int height,
                         const QVector<QVariantMap>& defects, bool includeDeleted = false);

/// 写出 labelme JSON（UTF-8，不转义中文），返回写到的路径。
QString writeLabelme(const QJsonObject& payload, const QString& path);

/// 读 labelme JSON，返回归一化后的矩形列表。
///
/// 只认轴对齐的 rectangle（也接受退化成一个点的 polygon，取其包围盒）。
/// 其它 shape_type 跳过 —— 焊缝缺陷是矩形，多边形轮廓不在标注范围内。
QVector<LabelmeShape> readLabelme(const QString& path);

}  // namespace weld