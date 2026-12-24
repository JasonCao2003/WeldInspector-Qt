#pragma once

#include <QImage>
#include <QString>
#include <QVariantMap>

#include <optional>

#include "dr/core/ImageData.h"
#include "dr/core/PixelSpacing.h"

namespace weld::dr {
namespace io {

struct RawImage {
    ImageData image;
    PixelSpacing spacing;
    QVariantMap tags;
    QSize displaySize;
    QString fileFormat;
    QString error;
    bool monochrome1 = false;

    std::optional<double> windowWidth;
    std::optional<double> windowLevel;

    bool ok() const { return error.isEmpty() && !image.isNull(); }
};

// 按绝对路径解码成 16bit 灰度
RawImage decodeRaw(const QString& absolutePath);

// 生成缩略图（目标尺寸内降采样）
QImage decodeThumbnail(const QString& absolutePath, const QSize& target);

// 当前构建是否支持解码该文件（缺 GDCM 时只有位图）
bool canDecode(const QString& absolutePath);

// 解码器是否支持 DICOM（编译期有无 GDCM）
bool hasDicomSupport();

}
}