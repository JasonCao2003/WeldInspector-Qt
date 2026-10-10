// 一张影像的**完整评定文档**（Prompt §5.7 的 schema）。
//
// 与 labelme_json 的分工：
//   * `labelme_json` 只认 label + points —— 它的读者是 labelme 本体和
//     AI 检测结果的导入导出，**不关心评片表单**。
//   * 本文件是「评定留痕」的完整载体：几何 + 评片表单 + 视图状态 +
//     像素间距 + 位深。
//
// ⚠️ 输出的 JSON **仍是合法 labelme 文件**（shapes / points / imageWidth …
//    一个不少），评片扩展字段是**额外**挂在旁边的键。labelme 打开它不会报错，
//    我们的 `readLabelme()` 也能照常读出缺陷框。反过来不成立：labelme
//    自己导出的文件没有这些扩展字段，读回来时全部取默认值 —— 这是
//    有意为之的容错，见 readReviewDocument。
//
// 坐标系：points 一律是**原始图像像素**坐标（不是视图坐标）。视图旋转 /
// 镜像存在 viewState 里，回读时再套用 —— 把变换烘进坐标会让这份 JSON
// 与原 DICOM 对不上。
#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

namespace weld {

/// 像素间距（mm/pixel）。
struct ReviewSpacing {
    double x = 1.0;
    double y = 1.0;
    QString unit = QStringLiteral("mm");
    /// false 表示这是默认值而非实测 —— 回读方据此决定 mm 读数可不可信。
    bool calibrated = false;

    bool operator==(const ReviewSpacing& other) const {
        return x == other.x && y == other.y && unit == other.unit &&
               calibrated == other.calibrated;
    }
};

/// 「评片说明」表单（Prompt §3.6 的字段，顺序即为界面顺序）。
struct ReviewForm {
    QString standard;       ///< 评片标准
    QString location;       ///< 定位
    QString verdict;        ///< 结论（合格 / 不合格）
    QString qualityGrade;   ///< 质量评级（I~IV）
    QString remarkOption;   ///< 备注选项（预置短语）
    QString remark;         ///< 自由备注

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

/// 视图状态。回读时用来把画面还原到评定当时的模样 —— 评审结论与
/// 「当时看到的窗宽窗位」是绑定的，只看框看不出所以然。
struct ReviewViewState {
    double zoom = 1.0;
    int windowWidth = 0;
    int windowLevel = 0;
    int rotation = 0;  ///< 90° 的倍数，逆时针为正，[0,4)
    bool hFlip = false;
    bool vFlip = false;
    bool inverted = false;

    bool operator==(const ReviewViewState& other) const {
        return zoom == other.zoom && windowWidth == other.windowWidth &&
               windowLevel == other.windowLevel && rotation == other.rotation &&
               hFlip == other.hFlip && vFlip == other.vFlip && inverted == other.inverted;
    }
};

/// 一条标注。轴对齐矩形（焊缝缺陷都是矩形）。
struct ReviewShape {
    int id = 0;                  ///< 与评片记录绑定的唯一 ID
    QString type = QStringLiteral("rect");
    QString label;               ///< 定性
    QString quality;             ///< 质量评级
    bool isRuler = false;        ///< 标尺类不参与缺陷统计
    double xMin = 0.0;
    double yMin = 0.0;
    double xMax = 0.0;
    double yMax = 0.0;

    // 定量三要素。参数为空表示本条没有定量。
    QString quantityParam;       ///< 孔径 / 长度 / 宽度 / 面积 / 黑度
    double quantityValue = 0.0;
    QString quantityUnit;        ///< mm / cm / px

    /// 原始 flags。**原样保留**：AI 检测路径塞了 confidence / severity_level /
    /// source / comment 等，回读时不能丢 —— 丢一次，人工复核看到的
    /// 置信度就再也回不来了。
    ///
    /// ⚠️ 写盘时只有**布尔**字段进 labelme 的 `flags`（labelme 要求它是
    ///    `str -> bool`）；其余元数据进 shape 的 `weld` 扩展对象，读回来
    ///    再并进这里。对外仍是「一整包元数据」，调用方无需区分。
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

/// 完整评定文档。
struct ReviewDocument {
    /// schema 版本。**写入时**固定为 kReviewSchemaVersion。
    QString version;
    QString imagePath;
    int width = 0;
    int height = 0;
    int bitDepth = 16;
    ReviewSpacing spacing;
    ReviewForm form;
    ReviewViewState view;
    QVector<ReviewShape> shapes;

    /// 加载时产生的告警（缺字段 / 版本不符 / 跳过的坏 shape）。
    ///
    /// ⚠️ 不抛异常。Prompt §5.7 明确要求「缺字段要能容错加载并给警告，
    ///    不能崩」—— 一份评片档案可能来自半年前的老版本，为了两个
    ///    缺失字段把用户的整份标注挡在外面是不可接受的。
    QStringList warnings;

    /// 逐字段相等（用于 round-trip 单测）。**不含 warnings** ——
    /// 告警是加载过程的副产物，不是文档内容。
    bool operator==(const ReviewDocument& other) const;
};

/// 当前 schema 版本。
inline constexpr const char* kReviewSchemaVersion = "1.0";

/// 打包成 JSON。
///
/// 输出的对象**同时是合法 labelme 文件**：含 version / flags / shapes /
/// imagePath / imageData / imageHeight / imageWidth，shapes 里的每一项
/// 含 label / points / group_id / description / shape_type / flags。
/// 评片扩展（imageBitDepth / pixelSpacing / review / viewState，以及
/// shape 里的 id / type / quantitative / quality / isRuler）是额外的键。
QJsonObject buildReviewDocument(const ReviewDocument& document);

/// 写出 JSON（UTF-8，不转义中文）。成功返回写到的绝对路径，失败返回空。
QString writeReviewDocument(const ReviewDocument& document, const QString& path);

/// 读入 JSON。
///
/// @param path 文件路径。
/// @param out  出参；失败时不修改。
/// @param document 读出的文档（含 warnings）。
/// @return 是否读到了**可用的**文档（文件能打开、是 JSON 对象、
///         shapes 是数组）。字段缺失不算失败，会记进 warnings。
bool readReviewDocument(const QString& path, ReviewDocument* document);

}  // namespace weld