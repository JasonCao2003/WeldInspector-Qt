// DICOM / TIFF / BMP / 位图 解码与归一化 —— 对应 Python 版 weldinspector/core/decode.py。
//
// 与 Python 版保持一致的行为契约：
//   * **格式识别走魔数**，不看扩展名（DICOM 文件经常没有扩展名）。
//   * **DICOM 取中间帧**（NumberOfFrames / 2），**TIFF 取第 0 页**。
//   * **归一化**：DICOM 按 WindowCenter/WindowWidth 做线性 VOI 变换
//     （PS3.3 C.11.2.1.2），缺失或非法时退化为 min-max；MONOCHROME1 反相回来。
//     16bit / 浮点 TIFF、BMP 一律 min-max 拉伸到 0-255。
//   * 统一输出 **8bit 灰度再转 3 通道 RGB**，与模型训练管线一致。
#pragma once

#include <QByteArray>
#include <QImage>
#include <QJsonArray>
#include <QString>
#include <QVariantMap>
#include <exception>
#include <string>

namespace weld {

inline constexpr const char* kFormatDicom = "DICOM";
inline constexpr const char* kFormatTiff = "TIFF";
inline constexpr const char* kFormatBmp = "BMP";
inline constexpr const char* kFormatImage = "IMAGE";

/// 需要「先转换、后展示」的格式。
bool isSpecialFormat(const QString& fileType);

/// 可导入的扩展名（仅用于文件对话框筛选；实际识别仍走魔数）。
QStringList imageSuffixes();

/// 解码失败。
///
/// ⚠️ **必须继承 `std::exception`。** 全工程有 30 多处
///    `catch (const std::exception&)` 负责把异常变成给用户看的提示
///    （`main.cpp`、`workers.cpp`、`main_window.cpp`、各页面…）。
///    本类早先是个「纯」类，于是这些 catch 一个都接不住它：
///    缺 GDCM 时解 `.dcm` 会一路逃到 `std::terminate` → SIGABRT，
///    日志里只留一句没有信息量的「未捕获异常」，`--output` 文件也不会写。
///    继承之后既能被通用 catch 接住（兜底），也能被
///    `catch (const DecodeError&)` 接住（带 message() 的精确提示）。
class DecodeError : public std::exception {
public:
    explicit DecodeError(QString message)
        : message_(std::move(message)), what_(message_.toStdString()) {}
    const QString& message() const { return message_; }
    const char* what() const noexcept override { return what_.c_str(); }

private:
    QString message_;
    std::string what_;  ///< what() 必须返回稳定指针，所以不能现场转换。
};

/// 一条可展示的 DICOM/TIFF 标签。
struct ImageTag {
    QString name;
    QString label;
    QString value;
};

/// 解码结果。``image`` 就是推理要用的那张图，**不要在它上面画框**。
struct DecodedImage {
    QImage image;
    QString fileType;
    /// ``{fileType, frameIndex, totalFrames, tags:[{name,label,value}]}``
    QVariantMap metadata;

    bool isSpecial() const { return isSpecialFormat(fileType); }
};

/// 按魔数判定格式，不看扩展名。识别不出返回空串。
QString sniffFormat(const QByteArray& data);

/// 把任意字节流解成一张 8bit RGB 图，并抽取可展示的元信息。
///
/// 抛 :class:`DecodeError` 表示无法解码 / 不支持的影像。
DecodedImage decodeImage(const QByteArray& data, const QString& filename = {});

/// 只探测尺寸（导入时用）。失败返回 false 且不抛异常 ——
/// 「存了原图但读不出尺寸」不该阻断导入，让解码阶段去报错。
bool probeImageSize(const QByteArray& data, int* width, int* height);

}  // namespace weld