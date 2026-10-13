// DICOM / TIFF / BMP / 位图 解码实现。
//
// 编译期开关：
//   WELD_HAVE_GDCM —— 有 GDCM 时才解 DICOM（含 JPEG/JPEG-LS/JPEG2000/RLE）。
//   WELD_HAVE_TIFF —— 有 libtiff 时走 libtiff 解 TIFF 第 0 页，
//                     否则回退 Qt 的 imageformats 插件。
//
// 缺 GDCM 时 DICOM 直接报错而不是静默产出黑图 —— 那比报错更难查。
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

// ⚠️ 版本判定必须在 include 之前 —— 3.2 把 ScalarType 挪进了gdcmPixelFormat.h，
//    而 2.x 里那个头文件不存在，所以 include 列表本身就要分版本。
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
// 3.2 把 PixelFormat 挪到了这里（2.x 在 gdcmTypes.h），且 ScalarType 变成了
// **嵌套类型** PixelFormat::ScalarType（2.x 是顶层的 gdcm::ScalarType）。
// 用别名统一，下面的 switch 写起来跟 2.x 一样。
#include <gdcmPixelFormat.h>
namespace weld { namespace gdcmcompat {
using ScalarType = ::gdcm::PixelFormat::ScalarType;
} }
#define WELD_GDCM_SCALARTYPE ::weld::gdcmcompat::ScalarType
#define WELD_GDCM_PIXELTYPE8 ::gdcm::PixelFormat::ScalarType
#else
// 2.x：ScalarType 是顶层类型，枚举值在 gdcm::PixelType 下。
#define WELD_GDCM_SCALARTYPE ::gdcm::ScalarType
#define WELD_GDCM_PIXELTYPE8 ::gdcm::PixelType
#endif
#include <gdcmString.h>
#include <gdcmTag.h>
#include <gdcmValue.h>
// ⚠️ 不要 include gdcmRescale{Slope,Intercept}.h / gdcmWindow{Center,Width}.h。
//    GDCM 3.2 起这几个头文件**已删除**（值类被 gdcm::Value + 字符串查表取代），
//    带上它们在 3.2 上直接编译失败。这里用 tagDouble() 按 VR 关键字取值，
//    2.x / 3.x 通吃 —— 移植各发行版时别再加回来。
#endif

#if WELD_HAVE_TIFF
#include <tiffio.h>
#endif

namespace weld {
namespace {

using Pixels = QVector<float>;

/// 线性拉伸到 0-255。常量图返回全 0，避免除零。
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

// VOI 变换与灰度转 RGB 只有 DICOM 路径用得到；libtiff 路径走 rasterToRgb。
// 无 GDCM 构建时它们没人调，包进宏里避免 -Wunused-function 报警。
#if WELD_HAVE_GDCM

/// 按窗宽窗位做线性 VOI 变换，缺失则 min-max 拉伸。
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

/// 8bit 灰度 -> RGB QImage。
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

#endif  // WELD_HAVE_GDCM

/// TIFF 解码回退（无 libtiff 时，或 libtiff 解不开时走 Qt）。
DecodedImage decodeTiffFallback(const QByteArray& data, const QString& filename);

/// 光栅数据 -> 8bit RGB。16bit / 浮点一律 min-max 拉伸到 0-255。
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

// ---------------------------------------------------------------- 栅格 / BMP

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

// ------------------------------------------------------------------- DICOM

#if WELD_HAVE_GDCM

// ---------------------------------------------------------------------------
// GDCM 版本兼容层
// ---------------------------------------------------------------------------
//
// ⚠️ **GDCM 3.x 的 API 破坏性变更很大**，移植各平台时必须过这一关：
//
//   | 能力            | GDCM 2.6              | GDCM 3.2                    |
//   |-----------------|-----------------------|-----------------------------|
//   | DataSet 归属    | Image::GetDataSet()   | **File**::GetDataSet()      |
//   | 取字符串        | ds.GetString(tag)     | 无此API（见下）|
//   | 元素查找        | ds.Find(tag)          | ds.FindDataElement(tag)     |
//   | 宽度/高度       | Image::GetWidth()     | Bitmap::GetColumns/GetRows  |
//   | 像素缓冲区| Image::GetBuffer()  | Bitmap::GetBuffer(char*)    |
//   | 像素类型枚举    | gdcm::PixelType::*    | gdcm::PixelFormat/ScalarType|
//   | gdcmRescale*.h  | 存在                   | **已删除**                  |
//
// 3.2 取值只能拿到**裸字节**（ByteValue），没有「字符串」概念，需要自己按
// DICOM 文本约定切分（\ 续行、多值以 \ 分隔、尾空格要trim）。
//
// 目标平台装的是哪个版本不可控：
//   * Arch / 较新 Fedora → GDCM 3.x（头文件在 gdcm-3.2/，Rescale*.h 已删）
//   * UOS V20 / 麒麟 V10（Debian 10 基座）→ **GDCM 2.6**
//   * Ubuntu 22.04 → GDCM 2.6/3.0；Ubuntu 24.04 → 3.0/3.2
// 所以两条路都要编译得过，且**行为必须一致**（数值对拍会盯着）。
// （WELD_GDCM_V3 宏在上面 include 之前就定好了。）

/// 按 DICOM 文本约定规整一个属性字符串：\ 分隔的多值 → " / "，
/// 续行反斜杠去掉，尾部空格/零字节裁掉。
///
/// Python 版 pydicom 拿到的是 `'1.0 \\ 2.0'` 这种字符串，代码里用
/// `_first()` 取第一个。规整后 `toDouble()` 只吃到第一个值，语义一致。
QString normalizeDicomText(const QByteArray& raw) {
    if (raw.isEmpty()) return {};
    // 值里可能含嵌入 NUL（定长数值域），按 NUL 截断。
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

/// 取一个 GDCM 属性并转成字符串（多值用 " / " 连接）。
QString tagString(const gdcm::DataSet& dataset, const gdcm::Tag& tag) {
#if WELD_GDCM_V3
    // 3.2：FindDataElement + DataElement::GetValue() → ByteValue 裸字节。
    // 注意不能 dynamic_cast 到 TagValue —— 3.2 里没有这个类了。
    if (!dataset.FindDataElement(tag)) return {};
    const gdcm::DataElement& element = dataset.GetDataElement(tag);
    if (element.IsEmpty()) return {};
    const gdcm::ByteValue* bytes = element.GetByteValue();
    if (bytes == nullptr) return {};
    return normalizeDicomText(bytes->GetPointer() ? QByteArray(bytes->GetPointer(),
                                                              int(bytes->GetLength()))
                                                 : QByteArray());
#else
    // 2.6：GetString 直接给字符串（多值已是 " / " 或原始反斜杠形式）。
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
    // 多值（"1.0 / 2.0"）取第一个 —— 与 Python 的 _first() 一致。
    return ok ? std::optional<double>(value) : std::nullopt;
}

DecodedImage decodeDicom(const QByteArray& data, const QString& filename) {
    // GDCM 的 ImageReader 只收文件名，所以先落临时文件。
    QTemporaryFile tempFile;
    tempFile.setAutoRemove(true);
    if (!tempFile.open()) {
        throw DecodeError(QStringLiteral("无法创建临时文件解码 DICOM：%1").arg(filename));
    }
    if (tempFile.write(data) != data.size() || !tempFile.flush()) {
        throw DecodeError(QStringLiteral("写入 DICOM 临时文件失败：%1").arg(filename));
    }

    gdcm::ImageReader reader;
    // ⚠️ **必须传 UTF-8，不能传 toLocal8Bit()。**
    //    GDCM 的 Reader::SetFileName 形参就叫 utf8path，Windows 下它用
    //    System::ConvertToUNC() → MultiByteToWideChar(**CP_UTF8**) 转宽字符再
    //    开文件（见 gdcmSystem.cxx / gdcmReader.cxx）。中文 Windows 的
    //    toLocal8Bit() 给的是 GBK/CP936 字节，GDCM 按 UTF-8 解释 → 路径乱掉
    //    → file_not_found → Read() 返回 false。表现就是「PNG 能导入、DICOM
    //    报解析失败」，且**只取决于路径里有没有非 ASCII 字符**：
    //    临时目录（QTemporaryFile 落在 %TEMP%）一旦含中文，这里必挂。
    //    Linux 侧 toUtf8() 同样是文件名原始字节（GDCM 直接 ifstream::open）。
    reader.SetFileName(tempFile.fileName().toUtf8().constData());
    if (!reader.Read()) {
        throw DecodeError(QStringLiteral("DICOM 解析失败：%1（压缩格式需 GDCM 的 JPEG/"
                                         "JPEG-LS/JPEG2000/RLE 支持）")
                              .arg(filename));
    }

    gdcm::Image& image = reader.GetImage();

    // 3.2 的 DataSet 挂在 File 上，不是 Image 上。Size/Buffer 也挪到了基类
    // Bitmap，且 GetBuffer 改成了「传缓冲区进去」的写法（返回 bool）。
#if WELD_GDCM_V3
    const gdcm::DataSet& dataset = reader.GetFile().GetDataSet();
    const size_t width = image.GetColumns();
    const size_t height = image.GetRows();
    // 3.2 的每像素字节数与通道数都由 PixelFormat 决定（Image 上没有
    // GetPixelSize / GetNumberOfScalarComponents 了）。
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

    // --- 帧选择：取中间帧 ---
    int totalFrames = 1;
    const QString framesText = tagString(dataset, gdcm::Tag(0x0028, 0x0008));
    if (!framesText.isEmpty()) totalFrames = qMax(1, framesText.toInt());
    const int frameIndex = totalFrames / 2;

    // --- 像素：按每像素字节数与通道数切 ---
    // ⚠️ 多帧（NumberOfFrames > 1）在 3.2 下 GetDimension(2) 才是帧数，
    //    2.x 的 GetBuffer() 返回的是全部帧连续内存。两边都按「帧偏移」取，
    //    所以这里只需要一个「单帧字节数」。
    size_t bytesPerPixel = 1;
#if WELD_GDCM_V3
    // 由 ScalarType 推每像素字节数，避免依赖已删除的 Image::GetPixelSize()。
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
        // ⚠️ 3.2 特有的三项。**不要**让它们落进 default 按 uint8 读 ——
        //    FLOAT16 / SINGLEBIT 那样会静默解出错误像素而不报任何错。
        case WELD_GDCM_PIXELTYPE8::FLOAT16:
            bytesPerPixel = 2;
            break;
        case WELD_GDCM_PIXELTYPE8::SINGLEBIT:
            bytesPerPixel = 1; // 1bit 打包，逐位解不在本工程范围
            break;
        default: // UNKNOWN
            bytesPerPixel = 1;
            break;
    }
#else
    bytesPerPixel = image.GetPixelSize();
#endif
    if (bytesPerPixel == 0) bytesPerPixel = 1;

    size_t frameBytes = bytesPerPixel * width * height;

    // 取本帧像素到自己的缓冲区。3.2 只能整块读，所以整帧拷一份 ——
    // 一帧 4K 大约 8MB，拷贝成本远低于「算错一帧」的代价。
    QByteArray frameBuffer;
    const char* frame = nullptr;
#if WELD_GDCM_V3
    if (image.GetDimension(2) > 0 && frameIndex >= int(image.GetDimension(2))) {
        // 越界不该发生（frameIndex 是 totalFrames/2），但别做越界读。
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
    // 缓冲区是逐帧连续的，直接按帧偏移取。
    frame = buffer + frameIndex * frameBytes;
#endif

    Pixels samples;
    samples.resize(qsizetype(width) * qsizetype(height));
    const bool monochrome = components == 1;

    // ⚠️ QVector::size() 返回 qsizetype（有符号 64 位），拿 size_t 与它比较会
    //    触发 -Wsign-compare。这里用 qsizetype 走全程，别改成 size_t。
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
            // 12bit 在 DICOM 里存成 16bit，直接按 uint16 读即可（GDCM 已经
            // 处理好存储布局；这里不做 >>4，因为 Python 侧也没做）。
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
            // ⚠️ 必须显式处理，不能落 default：FLOAT16 按 uint8 读会**静默**
            //    解出错误像素；SINGLEBIT 是 1bit 打包，本工程不支持逐位解，
            //    明确报错远好过解出一张看起来正常的垃圾图。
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
        // 多通道只取第一通道作灰度（与 Python 的 data[..., 0] 一致）。
        samples[i] = float(value);
    }

    // --- modality LUT 简化版：RescaleSlope / Intercept ---
    const auto slope = tagDouble(dataset, "RescaleSlope", gdcm::Tag(0x0028, 0x1053));
    const auto intercept =
        tagDouble(dataset, "RescaleIntercept", gdcm::Tag(0x0028, 0x1052));
    const double slopeValue = slope.value_or(1.0);
    const double interceptValue = intercept.value_or(0.0);
    if (slopeValue != 1.0 || interceptValue != 0.0) {
        for (float& sample : samples)
            sample = float(sample * slopeValue + interceptValue);
    }

    // --- VOI：窗宽窗位线性变换，缺失回退 min-max ---
    const auto center = tagDouble(dataset, "WindowCenter", gdcm::Tag(0x0028, 0x1050));
    const auto widthValue = tagDouble(dataset, "WindowWidth", gdcm::Tag(0x0028, 0x1051));
    QVector<uchar> gray = normalizeGray(samples, center, widthValue);

    // MONOCHROME1 表示「1 是黑」，要反相回来。
    const QString photometric =
        tagString(dataset, gdcm::Tag(0x0028, 0x0004));
    if (monochrome && photometric == QStringLiteral("MONOCHROME1")) {
        for (uchar& value : gray) value = uchar(255 - value);
    }

    QImage result = grayToRgb(gray, int(width), int(height));
    if (result.isNull()) {
        throw DecodeError(QStringLiteral("DICOM 像素转换失败：%1").arg(filename));
    }

    // --- 展示用标签 ---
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

#else  // !WELD_HAVE_GDCM

DecodedImage decodeDicom(const QByteArray& data, const QString& filename) {
    Q_UNUSED(data);
    throw DecodeError(QStringLiteral(
        "当前构建未启用 GDCM，无法解码 DICOM：%1。"
        "请安装 GDCM 后重新编译（GDCM 提供 JPEG/JPEG-LS/JPEG2000/RLE 支持）")
                          .arg(filename));
}

#endif  // WELD_HAVE_GDCM

/// 把 libtiff 读出的扫描线光栅转成 8bit RGB。
///
/// 16bit / 浮点按行做 min-max 拉伸（Python 版对多通道数组也是这么做的）。
QImage rasterToRgb(const QVector<uchar>& raster, int width, int height, int scanlineSize,
                   int bitsPerSample, int samplesPerPixel, int photometric) {
    if (width <= 0 || height <= 0 || scanlineSize <= 0) return {};
    if (raster.size() < scanlineSize * height) return {};
    if (samplesPerPixel < 1) samplesPerPixel = 1;

    // 每像素占用的实际字节数。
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
                    // TIFF 16bit 是大端。
                    const auto* pair = reinterpret_cast<const uint8_t*>(pixel + c * 2);
                    samples[index] = float(pair[0]) * 256.0f + float(pair[1]);
                } else {
                    samples[index] = float(pixel[c]);
                }
            }
        }
    }

    // PHOTOMETRIC_RGB(2) 是真彩色，其余按灰度处理（取第一通道后复制三份）。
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

    // 灰度：先把第一通道摊平成连续数组再 min-max。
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

// --------------------------------------------------------------------- TIFF

#if WELD_HAVE_TIFF

DecodedImage decodeTiff(const QByteArray& data, const QString& filename) {
    // libtiff 只接受文件名 —— 落临时文件。autoRemove 保证读失败也不留垃圾。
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

    // ⚠️ 取第 0 页：多页 TIFF 只读第一页（与 Python 版 pages[0] 一致）。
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

}  // namespace

// ===========================================================================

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

    // DICOM：偏移 128 处是 "DICM"；部分文件没有 preamble，改为嗅探隐式 VR 标记。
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
    // DICOM 只做魔数判定就能拿到尺寸，但要真解析 —— 失败就返回 false，
    // 由导入流程记一次「读不出尺寸」。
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

}  // namespace weld