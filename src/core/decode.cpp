#include "core/decode.h"

#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonObject>
#include <QStringList>
#include <QTemporaryFile>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>

#if WELD_HAVE_GDCM

#include <gdcmConfigure.h>
#if defined(GDCM_MAJOR_VERSION) && GDCM_MAJOR_VERSION >= 3
#define WELD_GDCM_V3 1
#else
#define WELD_GDCM_V3 0
#endif

#include <gdcmByteValue.h>
#include <gdcmDataElement.h>
#include <gdcmDataSet.h>
#include <gdcmFile.h>
#include <gdcmImage.h>
#include <gdcmImageHelper.h>
#include <gdcmImageReader.h>
#include <gdcmPhotometricInterpretation.h>
#if WELD_GDCM_V3
#include <gdcmPixelFormat.h>
namespace weld { namespace gdcmcompat {
using ScalarType = ::gdcm::PixelFormat::ScalarType;
} }
#define WELD_GDCM_SCALARTYPE ::weld::gdcmcompat::ScalarType
#define WELD_GDCM_PIXELTYPE8 ::gdcm::PixelFormat::ScalarType
#else
#define WELD_GDCM_SCALARTYPE ::gdcm::ScalarType
#define WELD_GDCM_PIXELTYPE8 ::gdcm::PixelType
#endif
#include <gdcmString.h>
#include <gdcmTag.h>
#include <gdcmValue.h>
#endif

#if WELD_HAVE_TIFF
#include <tiffio.h>
#endif

namespace weld {
namespace {

using Pixels = QVector<float>;

// 线性拉伸到 0-255
QVector<uchar> minMaxToUint8(const Pixels& data, size_t offset, size_t count) {
    QVector<uchar> out(int(count), 0);
    if (count == 0) return out;

    float lo = std::numeric_limits<float>::infinity();
    float hi = -std::numeric_limits<float>::infinity();
    for (size_t i = 0; i < count; ++i) {
        const float value = data[offset + i];
        if (!std::isfinite(value)) continue;
        lo = std::min(lo, value);
        hi = std::max(hi, value);
    }
    if (!std::isfinite(lo) || !std::isfinite(hi) || hi <= lo) return out;

    const float span = hi - lo;
    for (size_t i = 0; i < count; ++i) {
        const float scaled = (data[offset + i] - lo) / span;
        out[int(i)] = uchar(std::clamp(scaled * 255.0f, 0.0f, 255.0f));
    }
    return out;
}

#if WELD_HAVE_GDCM

// 按窗宽窗位做线性 VOI 变换，缺失则 min-max 拉伸
QVector<uchar> normalizeGray(const Pixels& data, std::optional<double> center,
                             std::optional<double> width) {
    const size_t count = data.size();
    QVector<uchar> out(int(count), 0);
    if (count == 0) return out;

    if (!center.has_value() || !width.has_value() || *width <= 0.0)
        return minMaxToUint8(data, 0, count);

    const double low = *center - *width / 2.0;
    for (size_t i = 0; i < count; ++i) {
        const double scaled = (double(data[i]) - low) / *width;
        out[int(i)] = uchar(std::clamp(scaled * 255.0, 0.0, 255.0));
    }
    return out;
}

// 8bit 灰度 -> RGB QImage
QImage grayToRgb(const QVector<uchar>& gray, int width, int height) {
    if (gray.size() != width * height || width <= 0 || height <= 0) return {};
    QImage image(width, height, QImage::Format_RGB888);
    for (int y = 0; y < height; ++y) {
        uchar* row = image.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const uchar value = gray[y * width + x];
            row[x * 3 + 0] = value;
            row[x * 3 + 1] = value;
            row[x * 3 + 2] = value;
        }
    }
    return image;
}

#endif

// TIFF 解码回退（无 libtiff 时，或 libtiff 解不开时走 Qt）
DecodedImage decodeTiffFallback(const QByteArray& data, const QString& filename);

// 光栅数据 -> 8bit RGB
QImage rasterToRgb(const QVector<uchar>& raster, int width, int height, int scanlineSize,
                   int bitsPerSample, int samplesPerPixel, int photometric);

QVariantMap tagsToMetadata(const QVariantMap& base, const QVector<ImageTag>& tags) {
    QVariantMap metadata = base;
    QJsonArray array;
    for (const ImageTag& tag : tags) {
        QJsonObject entry;
        entry.insert(QStringLiteral("name"), tag.name);
        entry.insert(QStringLiteral("label"), tag.label);
        entry.insert(QStringLiteral("value"), tag.value);
        array.append(entry);
    }
    metadata.insert(QStringLiteral("tags"), array);
    return metadata;
}


QImage loadRaster(const QByteArray& data, const QString& filename) {
    QBuffer buffer;
    buffer.setData(data);
    buffer.open(QIODevice::ReadOnly);

    QImageReader reader(&buffer);
    if (!reader.canRead()) {
        throw DecodeError(QStringLiteral("无法解码图片 %1：%2")
                              .arg(filename, reader.errorString()));
    }
    QImage image = reader.read();
    if (image.isNull()) {
        throw DecodeError(QStringLiteral("无法解码图片 %1：%2")
                              .arg(filename, reader.errorString()));
    }
    return image.convertToFormat(QImage::Format_RGB888);
}


#if WELD_HAVE_GDCM


// 按 DICOM 文本约定规整一个属性字符串：\ 分隔的多值 → " / "
QString normalizeDicomText(const QByteArray& raw) {
    if (raw.isEmpty()) return {};
    QByteArray text = raw;
    const int nul = text.indexOf('\0');
    if (nul >= 0) text.truncate(nul);

    QString joined;
    const QList<QByteArray> parts = text.split('\\');
    for (const QByteArray& part : parts) {
        QString value = QString::fromLatin1(part).trimmed();
        if (value.isEmpty()) continue;
        if (!joined.isEmpty()) joined += QStringLiteral(" / ");
        joined += value;
    }
    return joined.trimmed();
}

// 取一个 GDCM 属性并转成字符串（多值用 " / " 连接）
QString tagString(const gdcm::DataSet& dataset, const gdcm::Tag& tag) {
#if WELD_GDCM_V3
    if (!dataset.FindDataElement(tag)) return {};
    const gdcm::DataElement& element = dataset.GetDataElement(tag);
    if (element.IsEmpty()) return {};
    const gdcm::ByteValue* bytes = element.GetByteValue();
    if (bytes == nullptr) return {};
    return normalizeDicomText(bytes->GetPointer() ? QByteArray(bytes->GetPointer(),
                                                              int(bytes->GetLength()))
                                                 : QByteArray());
#else
    if (!dataset.Find(tag)) return {};
    return normalizeDicomText(dataset.GetString(tag).c_str());
#endif
}

std::optional<double> tagDouble(const gdcm::DataSet& dataset, const char* keyword,
                               const gdcm::Tag& tag) {
    const QString text = tagString(dataset, tag);
    if (text.isEmpty()) return std::nullopt;
    bool ok = false;
    const double value = text.toDouble(&ok);
    return ok ? std::optional<double>(value) : std::nullopt;
}

DecodedImage decodeDicom(const QByteArray& data, const QString& filename) {
    QTemporaryFile tempFile;
    tempFile.setAutoRemove(true);
    if (!tempFile.open()) {
        throw DecodeError(QStringLiteral("无法创建临时文件解码 DICOM：%1").arg(filename));
    }
    if (tempFile.write(data) != data.size() || !tempFile.flush()) {
        throw DecodeError(QStringLiteral("写入 DICOM 临时文件失败：%1").arg(filename));
    }

    gdcm::ImageReader reader;
    reader.SetFileName(tempFile.fileName().toUtf8().constData());
    if (!reader.Read()) {
        throw DecodeError(QStringLiteral("DICOM 解析失败：%1（压缩格式需 GDCM 的 JPEG/"
                                         "JPEG-LS/JPEG2000/RLE 支持）")
                              .arg(filename));
    }

    gdcm::Image& image = reader.GetImage();

#if WELD_GDCM_V3
    const gdcm::DataSet& dataset = reader.GetFile().GetDataSet();
    const size_t width = image.GetColumns();
    const size_t height = image.GetRows();
    const gdcm::PixelFormat pixelFormat = image.GetPixelFormat();
    const unsigned short components =
        std::max<unsigned short>(1, pixelFormat.GetSamplesPerPixel());
#else
    const gdcm::DataSet& dataset = image.GetDataSet();
    const size_t width = image.GetWidth();
    const size_t height = image.GetHeight();
    const gdcm::ScalarType scalarType = image.GetScalarType();
    const unsigned short components =
        std::max<unsigned short>(1, image.GetNumberOfScalarComponents());
#endif

    if (width == 0 || height == 0) {
        throw DecodeError(QStringLiteral("DICOM 尺寸非法：%1x%2").arg(width).arg(height));
    }

    int totalFrames = 1;
    const QString framesText = tagString(dataset, gdcm::Tag(0x0028, 0x0008));
    if (!framesText.isEmpty()) totalFrames = qMax(1, framesText.toInt());
    const int frameIndex = totalFrames / 2;

    size_t bytesPerPixel = 1;
#if WELD_GDCM_V3
    switch (pixelFormat.GetScalarType()) {
        case WELD_GDCM_PIXELTYPE8::UINT8:
        case WELD_GDCM_PIXELTYPE8::INT8:
            bytesPerPixel = 1;
            break;
        case WELD_GDCM_PIXELTYPE8::UINT12:
        case WELD_GDCM_PIXELTYPE8::INT12:
        case WELD_GDCM_PIXELTYPE8::UINT16:
        case WELD_GDCM_PIXELTYPE8::INT16:
            bytesPerPixel = 2;
            break;
        case WELD_GDCM_PIXELTYPE8::UINT32:
        case WELD_GDCM_PIXELTYPE8::INT32:
        case WELD_GDCM_PIXELTYPE8::FLOAT32:
            bytesPerPixel = 4;
            break;
        case WELD_GDCM_PIXELTYPE8::FLOAT64:
        case WELD_GDCM_PIXELTYPE8::UINT64:
        case WELD_GDCM_PIXELTYPE8::INT64:
            bytesPerPixel = 8;
            break;
        case WELD_GDCM_PIXELTYPE8::FLOAT16:
            bytesPerPixel = 2;
            break;
        case WELD_GDCM_PIXELTYPE8::SINGLEBIT:
            bytesPerPixel = 1;
            break;
        default:
            bytesPerPixel = 1;
            break;
    }
#else
    bytesPerPixel = image.GetPixelSize();
#endif
    if (bytesPerPixel == 0) bytesPerPixel = 1;

    size_t frameBytes = bytesPerPixel * width * height;

    QByteArray frameBuffer;
    const char* frame = nullptr;
#if WELD_GDCM_V3
    if (image.GetDimension(2) > 0 && frameIndex >= int(image.GetDimension(2))) {
        frameBytes = 0;
    }
    frameBuffer.resize(int(frameBytes));
    if (frameBytes == 0 || !image.GetBuffer(frameBuffer.data())) {
        throw DecodeError(QStringLiteral("DICOM 像素数据为空或长度不足：%1").arg(filename));
    }
    frame = frameBuffer.constData();
#else
    const size_t bufferLength = image.GetBufferLength();
    const char* buffer = image.GetBuffer();
    if (buffer == nullptr || bufferLength < frameBytes) {
        throw DecodeError(QStringLiteral("DICOM 像素数据为空或长度不足：%1").arg(filename));
    }
    frame = buffer + frameIndex * frameBytes;
#endif

    Pixels samples;
    samples.resize(qsizetype(width) * qsizetype(height));
    const bool monochrome = components == 1;

    for (qsizetype i = 0; i < samples.size(); ++i) {
        const char* pixel = frame + i * bytesPerPixel;
        double value = 0.0;
#if WELD_GDCM_V3
        switch (pixelFormat.GetScalarType()) {
            case WELD_GDCM_PIXELTYPE8::UINT8:
                value = double(uint8_t(*pixel));
                break;
            case WELD_GDCM_PIXELTYPE8::INT8:
                value = double(int8_t(*pixel));
                break;
            case WELD_GDCM_PIXELTYPE8::UINT12:
            case WELD_GDCM_PIXELTYPE8::UINT16:
                value = double(uint16_t(*reinterpret_cast<const uint16_t*>(pixel)));
                break;
            case WELD_GDCM_PIXELTYPE8::INT12:
            case WELD_GDCM_PIXELTYPE8::INT16:
                value = double(int16_t(*reinterpret_cast<const int16_t*>(pixel)));
                break;
            case WELD_GDCM_PIXELTYPE8::UINT32:
                value = double(*reinterpret_cast<const uint32_t*>(pixel));
                break;
            case WELD_GDCM_PIXELTYPE8::INT32:
                value = double(*reinterpret_cast<const int32_t*>(pixel));
                break;
            case WELD_GDCM_PIXELTYPE8::FLOAT32:
                value = double(*reinterpret_cast<const float*>(pixel));
                break;
            case WELD_GDCM_PIXELTYPE8::FLOAT64:
                value = *reinterpret_cast<const double*>(pixel);
                break;
            case WELD_GDCM_PIXELTYPE8::UINT64:
                value = double(*reinterpret_cast<const uint64_t*>(pixel));
                break;
            case WELD_GDCM_PIXELTYPE8::INT64:
                value = double(*reinterpret_cast<const int64_t*>(pixel));
                break;
            case WELD_GDCM_PIXELTYPE8::FLOAT16:
            case WELD_GDCM_PIXELTYPE8::SINGLEBIT:
            case WELD_GDCM_PIXELTYPE8::UNKNOWN:
                throw DecodeError(
                    QStringLiteral("暂不支持的 DICOM 像素类型（枚举 %1）：%2")
                        .arg(int(pixelFormat.GetScalarType()))
                        .arg(filename));
        }
#else
        switch (scalarType) {
            case gdcm::PixelType::UINT8:
            case gdcm::PixelType::INT8:
                value = double(*reinterpret_cast<const int8_t*>(pixel));
                break;
            case gdcm::PixelType::UINT12:
            case gdcm::PixelType::INT12:
            case gdcm::PixelType::UINT16:
            case gdcm::PixelType::INT16:
                value = double(*reinterpret_cast<const int16_t*>(pixel));
                break;
            case gdcm::PixelType::UINT32:
            case gdcm::PixelType::INT32:
                value = double(*reinterpret_cast<const int32_t*>(pixel));
                break;
            case gdcm::PixelType::FLOAT32:
                value = double(*reinterpret_cast<const float*>(pixel));
                break;
            case gdcm::PixelType::FLOAT64:
                value = *reinterpret_cast<const double*>(pixel);
                break;
            case gdcm::PixelType::UINT1:
            case gdcm::PixelType::UINT64:
            case gdcm::PixelType::INT64:
            default:
                value = double(*reinterpret_cast<const uint8_t*>(pixel));
                break;
        }
#endif
        samples[i] = float(value);
    }

    const auto slope = tagDouble(dataset, "RescaleSlope", gdcm::Tag(0x0028, 0x1053));
    const auto intercept =
        tagDouble(dataset, "RescaleIntercept", gdcm::Tag(0x0028, 0x1052));
    const double slopeValue = slope.value_or(1.0);
    const double interceptValue = intercept.value_or(0.0);
    if (slopeValue != 1.0 || interceptValue != 0.0) {
        for (float& sample : samples)
            sample = float(sample * slopeValue + interceptValue);
    }

    const auto center = tagDouble(dataset, "WindowCenter", gdcm::Tag(0x0028, 0x1050));
    const auto widthValue = tagDouble(dataset, "WindowWidth", gdcm::Tag(0x0028, 0x1051));
    QVector<uchar> gray = normalizeGray(samples, center, widthValue);

    const QString photometric =
        tagString(dataset, gdcm::Tag(0x0028, 0x0004));
    if (monochrome && photometric == QStringLiteral("MONOCHROME1")) {
        for (uchar& value : gray) value = uchar(255 - value);
    }

    QImage result = grayToRgb(gray, int(width), int(height));
    if (result.isNull()) {
        throw DecodeError(QStringLiteral("DICOM 像素转换失败：%1").arg(filename));
    }

    struct Wanted {
        const char* name;
        const char* label;
        gdcm::Tag tag;
    };
    const QVector<Wanted> wanted = {
        {"PatientID", "患者ID", gdcm::Tag(0x0010, 0x0020)},
        {"PatientName", "患者姓名", gdcm::Tag(0x0010, 0x0010)},
        {"StudyDate", "检查日期", gdcm::Tag(0x0008, 0x0020)},
        {"StudyDescription", "检查描述", gdcm::Tag(0x0008, 0x1030)},
        {"Modality", "成像模态", gdcm::Tag(0x0008, 0x0060)},
        {"Manufacturer", "设备厂商", gdcm::Tag(0x0008, 0x0070)},
        {"ManufacturerModelName", "设备型号", gdcm::Tag(0x0008, 0x1090)},
        {"KVP", "管电压(kV)", gdcm::Tag(0x0018, 0x0060)},
        {"TubeCurrent", "管电流(mA)", gdcm::Tag(0x0018, 0x1151)},
        {"ExposureTime", "曝光时间(ms)", gdcm::Tag(0x0018, 0x1150)},
        {"PixelSpacing", "像素间距(mm)", gdcm::Tag(0x0028, 0x0030)},
        {"SliceThickness", "层厚(mm)", gdcm::Tag(0x0018, 0x0050)},
        {"WindowCenter", "窗中心", gdcm::Tag(0x0028, 0x1050)},
        {"WindowWidth", "窗宽", gdcm::Tag(0x0028, 0x1051)},
        {"Rows", "图像行数", gdcm::Tag(0x0028, 0x0010)},
        {"Columns", "图像列数", gdcm::Tag(0x0028, 0x0011)},
        {"BitsAllocated", "像素位深", gdcm::Tag(0x0028, 0x0100)},
        {"PhotometricInterpretation", "光度解释", gdcm::Tag(0x0028, 0x0004)},
        {"NumberOfFrames", "帧数", gdcm::Tag(0x0028, 0x0008)},
    };

    QVector<ImageTag> tags;
    for (const Wanted& item : wanted) {
        const QString value = tagString(dataset, item.tag);
        if (value.isEmpty()) continue;
        tags.append({QString::fromLatin1(item.name), QString::fromUtf8(item.label), value});
    }
    tags.append({QStringLiteral("_frame"), QStringLiteral("解码帧"),
                 QStringLiteral("第 %1 / %2 帧").arg(frameIndex + 1).arg(totalFrames)});

    DecodedImage decoded;
    decoded.image = result;
    decoded.fileType = QString::fromLatin1(kFormatDicom);
    QVariantMap base;
    base.insert(QStringLiteral("fileType"), decoded.fileType);
    base.insert(QStringLiteral("frameIndex"), frameIndex);
    base.insert(QStringLiteral("totalFrames"), totalFrames);
    decoded.metadata = tagsToMetadata(base, tags);
    return decoded;
}

#else

DecodedImage decodeDicom(const QByteArray& data, const QString& filename) {
    Q_UNUSED(data);
    throw DecodeError(QStringLiteral(
        "当前构建未启用 GDCM，无法解码 DICOM：%1。"
        "请安装 GDCM 后重新编译（GDCM 提供 JPEG/JPEG-LS/JPEG2000/RLE 支持）")
                          .arg(filename));
}

#endif

// 把 libtiff 读出的扫描线光栅转成 8bit RGB
QImage rasterToRgb(const QVector<uchar>& raster, int width, int height, int scanlineSize,
                   int bitsPerSample, int samplesPerPixel, int photometric) {
    if (width <= 0 || height <= 0 || scanlineSize <= 0) return {};
    if (raster.size() < scanlineSize * height) return {};
    if (samplesPerPixel < 1) samplesPerPixel = 1;

    const int bytesPerSample = bitsPerSample > 8 ? 2 : 1;
    const int bytesPerPixel = bytesPerSample * samplesPerPixel;

    QImage out(width, height, QImage::Format_RGB888);
    Pixels samples(size_t(width) * height * samplesPerPixel);

    for (int y = 0; y < height; ++y) {
        const uchar* row = raster.constData() + size_t(y) * scanlineSize;
        for (int x = 0; x < width; ++x) {
            const uchar* pixel = row + size_t(x) * bytesPerPixel;
            for (int c = 0; c < samplesPerPixel; ++c) {
                const size_t index = size_t(y) * width * samplesPerPixel +
                                     size_t(x) * samplesPerPixel + size_t(c);
                if (bytesPerSample == 2) {
                    const auto* pair = reinterpret_cast<const uint8_t*>(pixel + c * 2);
                    samples[index] = float(pair[0]) * 256.0f + float(pair[1]);
                } else {
                    samples[index] = float(pixel[c]);
                }
            }
        }
    }

    const bool isRgb = samplesPerPixel >= 3 && photometric == 2;
    if (isRgb) {
        const QVector<uchar> channels = minMaxToUint8(samples, 0, samples.size());
        for (int y = 0; y < height; ++y) {
            uchar* dst = out.scanLine(y);
            for (int x = 0; x < width; ++x) {
                for (int c = 0; c < 3; ++c) {
                    const size_t index = size_t(y) * width * samplesPerPixel +
                                         size_t(x) * samplesPerPixel + size_t(c);
                    dst[x * 3 + c] = channels[int(index)];
                }
            }
        }
        return out;
    }

    const size_t pixelCount = size_t(width) * height;
    Pixels grayPixels(pixelCount);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            grayPixels[size_t(y) * width + size_t(x)] =
                samples[size_t(y) * width * samplesPerPixel +
                        size_t(x) * samplesPerPixel];
        }
    }
    const QVector<uchar> gray = minMaxToUint8(grayPixels, 0, grayPixels.size());
    for (int y = 0; y < height; ++y) {
        uchar* dst = out.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const uchar value = gray[y * width + x];
            dst[x * 3 + 0] = value;
            dst[x * 3 + 1] = value;
            dst[x * 3 + 2] = value;
        }
    }
    return out;
}

DecodedImage decodeTiffFallback(const QByteArray& data, const QString& filename) {
    QImage image = loadRaster(data, filename);
    DecodedImage decoded;
    decoded.image = image;
    decoded.fileType = QString::fromLatin1(kFormatTiff);

    QVector<ImageTag> tags;
    tags.append({QStringLiteral("size"), QStringLiteral("尺寸"),
                 QStringLiteral("%1 × %2").arg(image.width()).arg(image.height())});
    QVariantMap base;
    base.insert(QStringLiteral("fileType"), decoded.fileType);
    base.insert(QStringLiteral("page"), 0);
    decoded.metadata = tagsToMetadata(base, tags);
    return decoded;
}


#if WELD_HAVE_TIFF

DecodedImage decodeTiff(const QByteArray& data, const QString& filename) {
    QTemporaryFile tempFile;
    tempFile.setAutoRemove(true);
    if (!tempFile.open() || tempFile.write(data) != data.size() || !tempFile.flush()) {
        throw DecodeError(QStringLiteral("TIFF 临时文件写入失败：%1").arg(filename));
    }

    TIFF* tif = TIFFOpen(QFile::encodeName(tempFile.fileName()).constData(), "r");
    if (tif == nullptr) return decodeTiffFallback(data, filename);

    uint32_t width = 0, height = 0;
    TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width);
    TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height);
    if (width == 0 || height == 0) {
        TIFFClose(tif);
        return decodeTiffFallback(data, filename);
    }

    uint16_t bitsPerSample = 1, samplesPerPixel = 1, photometric = PHOTOMETRIC_MINISBLACK;
    uint16_t compression = COMPRESSION_NONE;
    TIFFGetFieldDefaulted(tif, TIFFTAG_BITSPERSAMPLE, &bitsPerSample);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLESPERPIXEL, &samplesPerPixel);
    TIFFGetFieldDefaulted(tif, TIFFTAG_PHOTOMETRIC, &photometric);
    TIFFGetFieldDefaulted(tif, TIFFTAG_COMPRESSION, &compression);

    TIFFSetDirectory(tif, 0);

    const tmsize_t scanlineSize = TIFFScanlineSize(tif);
    if (scanlineSize <= 0) {
        TIFFClose(tif);
        return decodeTiffFallback(data, filename);
    }

    QVector<uchar> raster(int(scanlineSize) * int(height), 0);
    bool ok = true;
    for (uint32_t row = 0; row < height; ++row) {
        if (TIFFReadScanline(tif, raster.data() + tmsize_t(row) * scanlineSize, row) < 0) {
            ok = false;
            break;
        }
    }
    TIFFClose(tif);
    if (!ok) return decodeTiffFallback(data, filename);

    QImage image = rasterToRgb(raster, int(width), int(height), int(scanlineSize),
                               int(bitsPerSample), int(samplesPerPixel), int(photometric));
    if (image.isNull()) return decodeTiffFallback(data, filename);

    QVector<ImageTag> tags;
    auto addTag = [&tags](const char* name, const char* label, const QString& value) {
        if (value.isEmpty()) return;
        tags.append({QString::fromLatin1(name), QString::fromUtf8(label), value});
    };
    addTag("BitsPerSample", "位深", QString::number(bitsPerSample));
    addTag("SamplesPerPixel", "通道数", QString::number(samplesPerPixel));
    addTag("Compression", "压缩方式", QString::number(compression));
    addTag("shape", "数组形状", QStringLiteral("(%1, %2)").arg(height).arg(width));
    addTag("page", "解码页", QStringLiteral("第 0 页"));

    DecodedImage decoded;
    decoded.image = image;
    decoded.fileType = QString::fromLatin1(kFormatTiff);
    QVariantMap base;
    base.insert(QStringLiteral("fileType"), decoded.fileType);
    base.insert(QStringLiteral("page"), 0);
    decoded.metadata = tagsToMetadata(base, tags);
    return decoded;
}

#else

DecodedImage decodeTiff(const QByteArray& data, const QString& filename) {
    return decodeTiffFallback(data, filename);
}

#endif

}


bool isSpecialFormat(const QString& fileType) {
    return fileType == QLatin1String(kFormatDicom) || fileType == QLatin1String(kFormatTiff) ||
           fileType == QLatin1String(kFormatBmp);
}

QStringList imageSuffixes() {
    return {".jpg", ".jpeg", ".png", ".webp", ".gif",  ".bmp",
            ".tif", ".tiff", ".dcm", ".dicom", ".ima"};
}

QString sniffFormat(const QByteArray& data) {
    if (data.size() < 12) return {};

    if (data.mid(128, 4) == QByteArrayLiteral("DICM")) return QString::fromLatin1(kFormatDicom);
    if (data.startsWith(QByteArrayLiteral("DICM"))) return QString::fromLatin1(kFormatDicom);

    if (data.startsWith(QByteArrayLiteral("II\x2a\x00")) ||
        data.startsWith(QByteArrayLiteral("II\x00\x2a")))
        return QString::fromLatin1(kFormatTiff);
    if (data.startsWith(QByteArrayLiteral("MM\x00\x2a")) ||
        data.startsWith(QByteArrayLiteral("MM\x2a\x00")))
        return QString::fromLatin1(kFormatTiff);

    if (data.startsWith(QByteArrayLiteral("BM"))) return QString::fromLatin1(kFormatBmp);
    if (data.startsWith(QByteArrayLiteral("\x89PNG\r\n\x1a\n")) ||
        data.startsWith(QByteArrayLiteral("\xff\xd8\xff")) ||
        data.startsWith(QByteArrayLiteral("GIF87a")) ||
        data.startsWith(QByteArrayLiteral("GIF89a")) ||
        (data.startsWith(QByteArrayLiteral("RIFF")) &&
         data.mid(8, 4) == QByteArrayLiteral("WEBP")))
        return QString::fromLatin1(kFormatImage);

    return {};
}

DecodedImage decodeImage(const QByteArray& data, const QString& filename) {
    if (data.isEmpty()) throw DecodeError(QStringLiteral("文件内容为空"));

    const QString format = sniffFormat(data);
    try {
        if (format == QLatin1String(kFormatDicom)) return decodeDicom(data, filename);
        if (format == QLatin1String(kFormatTiff)) return decodeTiff(data, filename);
        if (format == QLatin1String(kFormatBmp)) {
            QImage image = loadRaster(data, filename);
            DecodedImage decoded;
            decoded.image = image;
            decoded.fileType = QString::fromLatin1(kFormatBmp);
            QVector<ImageTag> tags = {{QStringLiteral("size"), QStringLiteral("尺寸"),
                                       QStringLiteral("%1 × %2")
                                           .arg(image.width())
                                           .arg(image.height())}};
            QVariantMap base;
            base.insert(QStringLiteral("fileType"), decoded.fileType);
            decoded.metadata = tagsToMetadata(base, tags);
            return decoded;
        }

        QImage image = loadRaster(data, filename);
        DecodedImage decoded;
        decoded.image = image;
        decoded.fileType = QString::fromLatin1(kFormatImage);
        QVector<ImageTag> tags = {
            {QStringLiteral("format"), QStringLiteral("格式"), QStringLiteral("IMAGE")},
            {QStringLiteral("size"), QStringLiteral("尺寸"),
             QStringLiteral("%1 × %2").arg(image.width()).arg(image.height())}};
        QVariantMap base;
        base.insert(QStringLiteral("fileType"), decoded.fileType);
        decoded.metadata = tagsToMetadata(base, tags);
        return decoded;
    } catch (const DecodeError&) {
        throw;
    } catch (const std::exception& error) {
        throw DecodeError(QStringLiteral("无法解码 %1：%2")
                              .arg(filename.isEmpty() ? QStringLiteral("文件") : filename,
                                   QString::fromUtf8(error.what())));
    }
}

bool probeImageSize(const QByteArray& data, int* width, int* height) {
    if (data.isEmpty()) return false;
    const QString format = sniffFormat(data);
    if (format == QLatin1String(kFormatDicom)) {
        try {
            const DecodedImage decoded = decodeDicom(data, {});
            if (width) *width = decoded.image.width();
            if (height) *height = decoded.image.height();
            return true;
        } catch (...) {
            return false;
        }
    }

    QBuffer buffer;
    buffer.setData(data);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const QSize size = reader.size();
    if (!size.isValid() || size.isEmpty()) return false;
    if (width) *width = size.width();
    if (height) *height = size.height();
    return true;
}

}