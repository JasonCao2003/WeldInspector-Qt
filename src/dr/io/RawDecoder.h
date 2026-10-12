// 评片用DICOM 解码 —— 保留 **16bit 原始灰度**。
//
// ⚠️ **与 core/decode.cpp 的分工（这是整个DR 子系统的前提）**
//
//   core/decode.cpp  →  8bit RGB，喂 ONNX 推理。它做三件本子系统不需要、
//                       且**破坏精度**的事：
//                         1. modality LUT（RescaleSlope / Intercept）
//                         2. VOI 线性拉伸（WindowCenter / WindowWidth）
//                         3. MONOCHROME1 反相
//                       对训练好的模型，这些是**契约的一部分**（模型就是在这套
//                       预处理上训的），一个字都不能改。
//
//   本文件             →  16bit 原值，供窗宽窗位 / 吸管 / 电子黑度计使用。
//
// ⚠️ 所以本文件**不做 VOI、不做 min-max、不做反相**。反相是显示期的事
//    （ImageCanvas 的 invert），必须在「用户选择之后」才发生。
//    一旦在这里归一化，16bit 的高灰度区分辨率就没了 —— 而评片判读缺陷
//    恰恰依赖那个区分度。
//
// 唯一保留的修正是 `RescaleSlope/Intercept`：它是模态变换（HU 一类的物理
// 标定），不是显示拉伸。DR 胶片一般 slope=1/intercept=0，保留它只为
// 兼容带 CT 标定的输入。
#pragma once

#include <QImage>
#include <QString>
#include <QVariantMap>

#include <optional>

#include "dr/core/ImageData.h"
#include "dr/core/PixelSpacing.h"

namespace weld::dr {
namespace io {

/// 解码结果。
struct RawImage {
    ImageData image;              ///< 16bit 原值（无效时 isNull()）
    PixelSpacing spacing;         ///< 来自 (0028,0030) / (0018,1164)
    QVariantMap tags;             ///< DICOM Tag 扁平表
    QSize displaySize;            ///< 原始像素尺寸（未经任何缩放）
    QString fileFormat;           ///< "DICOM" / "TIFF" / "IMAGE"
    QString error;                ///< 非空表示失败原因
    bool monochrome1 = false;     ///< MONOCHROME1：显示期需要反相

    /// 窗宽窗位：(0028,1051) WindowWidth / (0028,1050) WindowCenter。
    /// 无标签（非 DICOM / 设备没写）时 nullopt —— 由画布按直方图定默认。
    ///
    /// ⚠️ (0028,1050) 官方叫法是 WindowCenter，但它在线性 VOI 里就是
    ///    「窗位」，与 WindowLevelLut 的 windowLevel 对应。别被名字骗了。
    std::optional<double> windowWidth;
    std::optional<double> windowLevel;

    bool ok() const { return error.isEmpty() && !image.isNull(); }
};

/// 按绝对路径解码成 16bit 灰度。
///
/// 同步函数，**会阻塞**。调用方必须放到后台线程 —— 4096² DICOM 解码要
/// 300~800ms，直接调会冻住界面。
///
/// ⚠️ **失败一律通过返回值的 error 表达，不抛异常。** 复核页要能「标红
///    这一项并继续处理下一张」，弹模态框会打断批处理。
RawImage decodeRaw(const QString& absolutePath);

/// 生成缩略图（目标尺寸内降采样）。
///
/// 单独入口而不是让调用方自己 decodeRaw 再缩放：缩略图不需要 16bit 缓冲，
/// 更不需要建直方图。64×64 缩略图的路径要短得多。
QImage decodeThumbnail(const QString& absolutePath, const QSize& target);

/// 当前构建是否支持解码该文件（缺 GDCM 时只有位图）。
bool canDecode(const QString& absolutePath);

/// 解码器是否支持 DICOM（编译期有无 GDCM）。
bool hasDicomSupport();

}  // namespace io
}  // namespace weld::dr