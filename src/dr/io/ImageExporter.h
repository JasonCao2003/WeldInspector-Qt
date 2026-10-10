// 导出「图片 + 标注 JSON」（工具栏「另存为」的实现）。
//
// 为什么放在 dr/io 而不是 ui：
//   * 渲染只用到 ImageData + WindowLevelLut + QImage，全是 QtGui / core，
//     不碰任何 Widget —— 放在 io 层才能被脚本 / 命令行导出复用。
//   * 依赖方向是 io → core，与「UI 调 io」的既有方向一致，不会形成环。
//
// ⚠️ 两条不可让步的约束：
//
//   1. **标注坐标一律按原始图像坐标输出**，不做视图变换的反算。
//      用户可能旋转 / 镜像 / 缩放过，但存进 JSON 的必须是能与原 DICOM
//      对齐的坐标，否则这份 JSON 回读之后框会整体错位。
//
//   2. **8bit 输出必须经过 LUT**。ImageData 是 16bit 原始灰度，直接
//      取高 8 位会丢掉 W/L 的全部效果 —— 导出的图和屏幕上看到的不一样，
//      而用户是照着屏幕判读的。
#pragma once

#include <QImage>
#include <QString>
#include <QVector>

#include "dr/core/ImageData.h"
#include "dr/core/WindowLevelLut.h"
#include "dr/model/DefectOverlay.h"

namespace weld::dr::io {

/// 导出格式。
enum class ExportFormat {
    kPng,   ///< 无损，支持 8bit 灰度 / 16bit 灰度
    kJpeg,  ///< 有损压缩，**只能 8bit**
    kBmp,   ///< 无损，仅 8bit 灰度
    kTiff,  ///< 无损，支持 8bit / 16bit 灰度，归档首选
};

/// 导出参数。
struct ExportOptions {
    ExportFormat format = ExportFormat::kPng;
    /// 16bit 输出（仅 PNG / TIFF 支持；其它格式会自动降级为 8bit）。
    bool bitDepth16 = false;
    /// 是否把缺陷框画进图片（评片留痕图）。
    ///
    /// ⚠️ 默认**开**：DR 评片的结论要能追溯到「当时看到的是哪张图、
    ///    框画在哪」。但也允许关掉 —— 有时要交一张干净的底图去排版。
    bool burnOverlays = true;
    /// 烧录框时是否**同时画类别文字**。
    ///
    /// 文字挂在框上沿，密集缺陷时会互相遮挡（屏幕上已因此去掉）；
    /// 导出留痕图默认仍带文字（评审方靠它认类别），但允许只留彩色框。
    /// ⚠️ 仅在 `burnOverlays == true` 时有效。
    bool burnText = true;
    /// JPEG 质量（其余格式忽略）。下限 70：低于此值焊缝附近的小气孔
    /// 出现明显块效应，而「孔径 1.2mm」正是在这种图上量的。
    int jpegQuality = 92;
};

/// 单次导出的结果。
struct ExportResult {
    bool ok = false;
    QString error;      ///< ok == false 时给出原因
    QString imagePath;  ///< 实际写出的图片路径
    QString jsonPath;   ///< 实际写出的 JSON 路径
    qint64 imageBytes = 0;
    qint64 jsonBytes = 0;
};

/// 扩展名 → 格式。
///
/// @param extension 含或不含点都行（".png" / "png"），大小写不敏感。
/// @param outFormat 出参；未知扩展名时**不修改**。
/// @return 是否识别成功。
bool exportFormatFromExtension(const QString& extension, ExportFormat* outFormat);

/// 格式 → 规范扩展名（不含点）。
QString exportFormatSuffix(ExportFormat format);

/// 由「用户选定的基名 + 导出格式」推出**实际写出的图片文件名**（含扩展名，
/// 不含目录）。
///
/// ⚠️ 与 `exportImageAndJson` 落盘时的命名是**同一套规则**（剥掉用户写的
///    后缀、按 format 重新补）。调用方把它写进 JSON 的 `imagePath`，才能
///    保证「JSON 指向的底图」与「实际写出的图」对得上 —— 否则把 JSON
///    交给 labelme，它找不到那张图，标注就「悬空」了。
QString exportImageFileName(const QString& basePath, ExportFormat format);

/// 格式 → Qt 的文件格式枚举字符串（供 QImageWriter 用）。
QString exportFormatWriterKey(ExportFormat format);

/// 渲染 8bit 显示图（16bit 经 LUT 映射）。
///
/// @param lut      当前窗宽窗位。**必须**传，否则导出结果与屏幕不一致。
/// @param overlays 缺陷框；为空或 burnOverlays == false 时不画。
/// @param selectedIndex 需要高亮的框下标；-1 表示不高亮。
/// @param burnText 是否在框上沿画类别文字（仅 burnOverlays 为真时有效）。
QImage renderDisplayImage(const ImageData& image, const WindowLevelLut& lut,
                          const QVector<DefectOverlay>& overlays, bool burnOverlays,
                          int selectedIndex = -1, bool burnText = true);

/// 渲染 16bit 灰度图（TIFF / PNG 归档用）。
///
/// ⚠️ **不做 VOI 归一化、不加窗宽窗位**。这是原始像素值：归档件必须
///    能被别的软件按同样的像素值重新算出黑度。走一遍 LUT 就毁了。
QImage renderGray16(const ImageData& image);

/// 一次写出「图片 + 同名 JSON」。
///
/// @param basePath 用户在文件对话框里选定的路径，**扩展名可以不带**
///        （会按 format 补上）。
/// @param labelmeJson 已构造好的 labelme JSON 文本（调用方负责内容）。
/// @return ok == false 时 error 有值，且**两张文件都不会留下半成品**：
///         图片先写临时名，成功后才改名，JSON 同理。
ExportResult exportImageAndJson(const QString& basePath, const ExportOptions& options,
                                 const QImage& renderedImage, const QString& labelmeJson);

}  // namespace weld::dr::io