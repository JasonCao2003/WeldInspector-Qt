#include "dr/io/RawDecoder.h"

#include <QFileInfo>
#include <QImageReader>
#include <QStringList>

#include <algorithm>
#include <cstring>
#include <cstdint>
#include <optional>
#include <vector>

#include "app/logging.h"
#include "core/decode.h"  // sniffFormat —— 魔数识别，DR 侧复用同一套判定
#include "dr/core/WindowLevelLut.h"

#if WELD_HAVE_GDCM

// ⚠️ 版本判定必须在 include 之前 —— 3.2 把 ScalarType 挪进了
//    gdcmPixelFormat.h，而 2.x 里那个头文件不存在，所以 include 列表本身
//    就要分版本。与 core/decode.cpp 保持完全一致的写法。
#include <gdcmConfigure.h>
#if defined(GDCM_MAJOR_VERSION) && GDCM_MAJOR_VERSION >= 3
#define DR_GDCM_V3 1
#else
#define DR_GDCM_V3 0
#endif

#include <gdcmByteValue.h>
#include <gdcmDataElement.h>
#include <gdcmDataSet.h>
#include <gdcmFile.h>
#include <gdcmImage.h>
#include <gdcmImageHelper.h>
#include <gdcmImageReader.h>
#include <gdcmString.h>
#include <gdcmTag.h>
#include <gdcmValue.h>
#if DR_GDCM_V3
#include <gdcmPixelFormat.h>
namespace weld {
namespace dr {
namespace io {
namespace gdcmcompat {
using ScalarType = ::gdcm::PixelFormat::ScalarType;
}  // namespace gdcmcompat
}  // namespace io
}  // namespace dr
}  // namespace weld
#define DR_GDCM_SCALARTYPE ::weld::dr::io::gdcmcompat::ScalarType
#define DR_GDCM_PIXELTYPE8 ::gdcm::PixelFormat::ScalarType
#else
#define DR_GDCM_SCALARTYPE ::gdcm::ScalarType
#define DR_GDCM_PIXELTYPE8 ::gdcm::PixelType
#endif

#endif  // WELD_HAVE_GDCM

namespace weld::dr {
namespace io {

/// 按扩展名判断是否 DICOM（快筛）。
///
/// ⚠️ 不做魔数嗅探：真正的判断在解码器里（sniffFormat）。无扩展名的
///    DICOM 在 DR 库里很常见，靠后缀判会漏掉一大半。这里只用来决定
///    「要不要先试 DICOM 解码」，试错最多白读一次文件头。
bool isDicomSuffix(const QString& fileName) {
    static const QStringList kSuffixes = {
        QStringLiteral(".dcm"), QStringLiteral(".dicom"), QStringLiteral(".ima"),
        QStringLiteral(".dic"),  QStringLiteral(".dcm30"), QStringLiteral(".v2")};
    const int dot = fileName.lastIndexOf(QLatin1Char('.'));
    if (dot < 0) return false;
    return kSuffixes.contains(fileName.mid(dot).toLower());
}

namespace {

constexpr const char* kLogger = "dr.io.rawdecoder";

#if WELD_HAVE_GDCM

/// DICOM 文本值的清洗：去尾空格、截断到 NUL、反斜杠多值拼成 " / "。
QString normalizeDicomText(const QByteArray& raw) {
    QByteArray bytes = raw;
    const int nul = bytes.indexOf('\0');
    if (nul >= 0) bytes.truncate(nul);

    QString text = QString::fromLatin1(bytes).trimmed();
    if (text.isEmpty()) return {};

    // 多值分隔符是**反斜杠**（不是 JSON 的逗号）。GDCM 的 GetString 在
    // 2.x 会自己拼成 " / "，但 3.x 的 ByteValue 保留原始反斜杠。
    if (text.contains(QLatin1Char('\\'))) {
        QStringList parts = text.split(QLatin1Char('\\'));
        parts.removeAll(QString());
        text = parts.join(QStringLiteral(" / "));
    }
    return text;
}

QString tagString(const gdcm::DataSet& dataset, const gdcm::Tag& tag) {
#if DR_GDCM_V3
    if (!dataset.FindDataElement(tag)) return {};
    const gdcm::DataElement& element = dataset.GetDataElement(tag);
    if (element.IsEmpty()) return {};
    const gdcm::ByteValue* bytes = element.GetByteValue();
    if (bytes == nullptr) return {};
    return normalizeDicomText(bytes->GetPointer()
                                  ? QByteArray(bytes->GetPointer(), int(bytes->GetLength()))
                                  : QByteArray());
#else
    if (!dataset.Find(tag)) return {};
    return normalizeDicomText(dataset.GetString(tag).c_str());
#endif
}

std::optional<double> tagDouble(const gdcm::DataSet& dataset, const gdcm::Tag& tag) {
    const QString text = tagString(dataset, tag);
    if (text.isEmpty()) return std::nullopt;
    bool ok = false;
    const double value = text.toDouble(&ok);
    return ok ? std::optional<double>(value) : std::nullopt;
}

/// 按标量类型把一个源像素取成 double。
std::optional<double> scalarToDouble(const void* pixel, DR_GDCM_SCALARTYPE type) {
#if DR_GDCM_V3
    switch (type) {
        case DR_GDCM_PIXELTYPE8::UINT8:
        case DR_GDCM_PIXELTYPE8::INT8:
            return double(*reinterpret_cast<const int8_t*>(pixel));
        case DR_GDCM_PIXELTYPE8::UINT12:
        case DR_GDCM_PIXELTYPE8::INT12:
        case DR_GDCM_PIXELTYPE8::UINT16:
        case DR_GDCM_PIXELTYPE8::INT16:
            return double(*reinterpret_cast<const uint16_t*>(pixel));
        case DR_GDCM_PIXELTYPE8::UINT32:
        case DR_GDCM_PIXELTYPE8::INT32:
            return double(*reinterpret_cast<const int32_t*>(pixel));
        case DR_GDCM_PIXELTYPE8::FLOAT32:
            return double(*reinterpret_cast<const float*>(pixel));
        case DR_GDCM_PIXELTYPE8::FLOAT64:
            return *reinterpret_cast<const double*>(pixel);
        default:
            return std::nullopt;
    }
#else
    switch (type) {
        case DR_GDCM_PIXELTYPE8::UINT8:
        case DR_GDCM_PIXELTYPE8::INT8:
            return double(*reinterpret_cast<const int8_t*>(pixel));
        case DR_GDCM_PIXELTYPE8::UINT12:
        case DR_GDCM_PIXELTYPE8::INT12:
        case DR_GDCM_PIXELTYPE8::UINT16:
        case DR_GDCM_PIXELTYPE8::INT16:
            return double(*reinterpret_cast<const uint16_t*>(pixel));
        case DR_GDCM_PIXELTYPE8::UINT32:
        case DR_GDCM_PIXELTYPE8::INT32:
            return double(*reinterpret_cast<const int32_t*>(pixel));
        case DR_GDCM_PIXELTYPE8::FLOAT32:
            return double(*reinterpret_cast<const float*>(pixel));
        case DR_GDCM_PIXELTYPE8::FLOAT64:
            return *reinterpret_cast<const double*>(pixel);
        case DR_GDCM_PIXELTYPE8::UINT1:
            return double(*reinterpret_cast<const uint8_t*>(pixel)) * 65535.0;
        default:
            return std::nullopt;
    }
#endif
}

/// 抽取展示用 Tag。
QVariantMap collectTags(const gdcm::DataSet& dataset) {
    /// 白名单 + 各自的 VR。
    ///
    /// ⚠️ VR 直接**写死**，不从 GDCM 反查：3.2 已经没有
    ///    `Tag::GetKeyword()` / `DataElement::GetVRFromKeyword()`，
    ///    而这几十个标准 Tag 的 VR 是恒定的（DICOM PS3.6 定义），
    ///    写死反而跨版本稳定。
    struct Wanted {
        const char* name;
        gdcm::Tag tag;
        const char* vr;
    };
    // ⚠️ 只收评片/判读真正会看的字段。全量塞进 TagViewerDialog 反而要滚动
    //    几百行才能找到 (0028,0030)。
    // 只收评片/判读真正会看的字段。全量塞进 TagViewerDialog 反而要滚动
    // 几百行才能找到 (0028,0030)。
    const QVector<Wanted> wanted = {
        {"PatientID", gdcm::Tag(0x0010, 0x0020), "LO"},
        {"PatientName", gdcm::Tag(0x0010, 0x0010), "PN"},
        {"StudyDate", gdcm::Tag(0x0008, 0x0020), "DA"},
        {"StudyDescription", gdcm::Tag(0x0008, 0x1030), "LO"},
        {"Modality", gdcm::Tag(0x0008, 0x0060), "CS"},
        {"Manufacturer", gdcm::Tag(0x0008, 0x0070), "LO"},
        {"ManufacturerModelName", gdcm::Tag(0x0008, 0x1090), "LO"},
        {"KVP", gdcm::Tag(0x0018, 0x0060), "DS"},
        {"TubeCurrent", gdcm::Tag(0x0018, 0x1151), "IS"},
        {"ExposureTime", gdcm::Tag(0x0018, 0x1150), "IS"},
        {"DistanceSourceToDetector", gdcm::Tag(0x0018, 0x1111), "DS"},
        {"PixelSpacing", gdcm::Tag(0x0028, 0x0030), "DS"},
        {"ImagerPixelSpacing", gdcm::Tag(0x0018, 0x1164), "DS"},
        {"SliceThickness", gdcm::Tag(0x0018, 0x0050), "DS"},
        {"WindowCenter", gdcm::Tag(0x0028, 0x1050), "DS"},
        {"WindowWidth", gdcm::Tag(0x0028, 0x1051), "DS"},
        {"Rows", gdcm::Tag(0x0028, 0x0010), "US"},
        {"Columns", gdcm::Tag(0x0028, 0x0011), "US"},
        {"BitsAllocated", gdcm::Tag(0x0028, 0x0100), "US"},
        {"PixelRepresentation", gdcm::Tag(0x0028, 0x0103), "US"},
        {"PhotometricInterpretation", gdcm::Tag(0x0028, 0x0004), "CS"},
        {"NumberOfFrames", gdcm::Tag(0x0028, 0x0008), "IS"},
        {"RescaleSlope", gdcm::Tag(0x0028, 0x1053), "DS"},
        {"RescaleIntercept", gdcm::Tag(0x0028, 0x1052), "DS"},
    };

    QVariantMap tags;
    for (const Wanted& item : wanted) {
        const QString value = tagString(dataset, item.tag);
        if (value.isEmpty()) continue;

        // 带进 (Group,Element) 与 VR —— TagViewerDialog 要按 Group 分组树，
        // 而「值是什么类型」决定了用户该不该照抄（DS 是数字串，UI 是文本）。
        QVariantMap entry;
        entry.insert(QStringLiteral("value"), value);
        entry.insert(QStringLiteral("group"), QStringLiteral("%1").arg(item.tag.GetGroup(), 4, 16, QLatin1Char('0')));
        entry.insert(QStringLiteral("element"), QStringLiteral("%1").arg(item.tag.GetElement(), 4, 16, QLatin1Char('0')));
        entry.insert(QStringLiteral("vr"), QString::fromLatin1(item.vr));
        tags.insert(QString::fromLatin1(item.name), entry);
    }
    return tags;
}

#endif  // WELD_HAVE_GDCM

}  // namespace

bool hasDicomSupport() {
#if WELD_HAVE_GDCM
    return true;
#else
    return false;
#endif
}

bool canDecode(const QString& absolutePath) {
    const QFileInfo info(absolutePath);
    if (!info.isFile()) return false;

    const QString suffix = info.suffix().toLower();
    // 位图类一律能解（Qt 插件兜底）。
    if (suffix == QStringLiteral("png") || suffix == QStringLiteral("bmp") ||
        suffix == QStringLiteral("jpg") || suffix == QStringLiteral("jpeg")) {
        return true;
    }
#if WELD_HAVE_GDCM
    if (suffix == QStringLiteral("dcm") || suffix == QStringLiteral("dicom") ||
        suffix == QStringLiteral("ima") || suffix == QStringLiteral("tif") ||
        suffix == QStringLiteral("tiff")) {
        return true;
    }
#endif
    // 扩展名不可靠时按魔数再判一次（DICOM 常常没有扩展名）。
    QFile file(absolutePath);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QByteArray head = file.read(160);
    file.close();
    const QString format = sniffFormat(head);
    if (format == QString::fromLatin1(kFormatDicom)) return hasDicomSupport();
    return !format.isEmpty();
}

RawImage decodeRaw(const QString& absolutePath) {
    RawImage result;
    const QFileInfo info(absolutePath);
    if (!info.isFile()) {
        result.error = QStringLiteral("文件不存在：%1").arg(absolutePath);
        return result;
    }

    // 魔数识别优先于扩展名 —— DICOM 文件经常被存成 .dcm 甚至无扩展名。
    QFile probe(absolutePath);
    if (!probe.open(QIODevice::ReadOnly)) {
        result.error = QStringLiteral("无法读取：%1").arg(absolutePath);
        return result;
    }
    const QByteArray head = probe.read(160);
    probe.close();
    const QString format = sniffFormat(head);
    result.fileFormat = format;

#if WELD_HAVE_GDCM
    if (format == QString::fromLatin1(kFormatDicom) ||
        isDicomSuffix(info.fileName())) {
        gdcm::ImageReader reader;
        reader.SetFileName(info.absoluteFilePath().toLocal8Bit().constData());
        if (!reader.Read()) {
            result.error = QStringLiteral("DICOM 解析失败（压缩格式需 GDCM 支持）");
            return result;
        }

        gdcm::Image& image = reader.GetImage();
#if DR_GDCM_V3
        const gdcm::DataSet& dataset = reader.GetFile().GetDataSet();
        const size_t width = image.GetColumns();
        const size_t height = image.GetRows();
        const gdcm::PixelFormat pixelFormat = image.GetPixelFormat();
        const unsigned short components =
            std::max<unsigned short>(1, pixelFormat.GetSamplesPerPixel());
        const DR_GDCM_SCALARTYPE scalarType = pixelFormat.GetScalarType();
#else
        const gdcm::DataSet& dataset = image.GetDataSet();
        const size_t width = image.GetWidth();
        const size_t height = image.GetHeight();
        const DR_GDCM_SCALARTYPE scalarType = image.GetScalarType();
        const unsigned short components =
            std::max<unsigned short>(1, image.GetNumberOfScalarComponents());
#endif

        if (width == 0 || height == 0) {
            result.error = QStringLiteral("DICOM 尺寸非法：%1×%2").arg(width).arg(height);
            return result;
        }

        // 帧选择：与 core/decode 保持一致，取中间帧。
        int totalFrames = 1;
        const QString framesText = tagString(dataset, gdcm::Tag(0x0028, 0x0008));
        if (!framesText.isEmpty()) totalFrames = qMax(1, framesText.toInt());
        const size_t frameIndex = size_t(totalFrames / 2);

        size_t bytesPerPixel = 0;
        switch (scalarType) {
#if DR_GDCM_V3
            case DR_GDCM_PIXELTYPE8::UINT8:
            case DR_GDCM_PIXELTYPE8::INT8:
                bytesPerPixel = 1;
                break;
            case DR_GDCM_PIXELTYPE8::UINT12:
            case DR_GDCM_PIXELTYPE8::INT12:
            case DR_GDCM_PIXELTYPE8::UINT16:
            case DR_GDCM_PIXELTYPE8::INT16:
                bytesPerPixel = 2;
                break;
            case DR_GDCM_PIXELTYPE8::UINT32:
            case DR_GDCM_PIXELTYPE8::INT32:
            case DR_GDCM_PIXELTYPE8::FLOAT32:
                bytesPerPixel = 4;
                break;
            case DR_GDCM_PIXELTYPE8::FLOAT64:
                bytesPerPixel = 8;
                break;
            case DR_GDCM_PIXELTYPE8::SINGLEBIT:
            case DR_GDCM_PIXELTYPE8::UNKNOWN:
                result.error = QStringLiteral("DICOM 像素类型不支持：%1")
                                   .arg(int(scalarType));
                return result;
            default:
                result.error = QStringLiteral("DICOM 像素类型未知：%1").arg(int(scalarType));
                return result;
#else
            case DR_GDCM_PIXELTYPE8::UINT8:
            case DR_GDCM_PIXELTYPE8::INT8:
                bytesPerPixel = 1;
                break;
            case DR_GDCM_PIXELTYPE8::UINT12:
            case DR_GDCM_PIXELTYPE8::INT12:
            case DR_GDCM_PIXELTYPE8::UINT16:
            case DR_GDCM_PIXELTYPE8::INT16:
                bytesPerPixel = 2;
                break;
            case DR_GDCM_PIXELTYPE8::UINT32:
            case DR_GDCM_PIXELTYPE8::INT32:
            case DR_GDCM_PIXELTYPE8::FLOAT32:
                bytesPerPixel = 4;
                break;
            case DR_GDCM_PIXELTYPE8::FLOAT64:
                bytesPerPixel = 8;
                break;
            default:
                result.error = QStringLiteral("DICOM 像素类型未知：%1").arg(int(scalarType));
                return result;
#endif
        }

        // 帧缓冲。⚠️ GetBuffer 在 3.2 上是「传缓冲区进去、返回 bool」，
        // 2.x 是无参返回裸指针 —— 两边都要编。
        const size_t rowBytes = size_t(width) * components * bytesPerPixel;
        const size_t frameBytes = rowBytes * size_t(height);
        // ⚠️ **两个大版本的签名完全不同**：
        //    2.x  char* GetBuffer()                      —— 返回内部指针
        //    3.x  bool GetBuffer(char*) const            —— 由调用方分配并传入
        //    （core/decode.cpp 里的 `GetBuffer(owned.data(), size)` 那一版
        //      是 GDCM 3.0；3.2 又改回单参数了。别照抄，别想当然。）
        const char* buffer = nullptr;
        size_t totalBytes = 0;
#if DR_GDCM_V3
        std::vector<char> owned;
        totalBytes = image.GetBufferLength();
        if (totalBytes == 0) {
            result.error = QStringLiteral("DICOM 像素缓冲长度为空（压缩格式需 GDCM 支持）");
            return result;
        }
        owned.resize(totalBytes);
        if (!image.GetBuffer(owned.data())) {
            result.error = QStringLiteral("DICOM 像素读取失败（压缩格式需 GDCM 支持）");
            return result;
        }
        // owned 在本函数作用域内存活 —— 指针在循环结束前始终有效。
        buffer = owned.data();
#else
        buffer = image.GetBuffer();
        if (buffer == nullptr) {
            result.error = QStringLiteral("DICOM 像素缓冲为空");
            return result;
        }
        totalBytes = frameBytes * size_t(totalFrames);
#endif

        if (totalBytes < frameBytes * (frameIndex + 1)) {
            // 帧数与实际缓冲不符（有些设备把 NumberOfFrames 写得离谱）。
            // 退到第 0 帧，总比整张图读不出来强。
            Logger::instance().app(
                QStringLiteral("WARNING"), QString::fromLatin1(kLogger),
                QStringLiteral("帧缓冲长度异常：声明 %1 帧 / 需 %2 字节 / 实有 %3 字节，取第 0 帧")
                    .arg(totalFrames)
                    .arg(frameBytes * (frameIndex + 1))
                    .arg(totalBytes));
            buffer += 0;
        } else {
            buffer += frameIndex * frameBytes;
        }

        // 逐像素取值 → uint16。
        ImageData decoded = ImageData::create(int(width), int(height));
        const double slope = tagDouble(dataset, gdcm::Tag(0x0028, 0x1053)).value_or(1.0);
        const double intercept = tagDouble(dataset, gdcm::Tag(0x0028, 0x1052)).value_or(0.0);

        for (int y = 0; y < int(height); ++y) {
            quint16* row = decoded.mutableScanLine(y);
            if (row == nullptr) continue;
            const char* line = buffer + size_t(y) * rowBytes;
            for (int x = 0; x < int(width); ++x) {
                const void* pixel = line + size_t(x) * components * bytesPerPixel;
                const std::optional<double> value = scalarToDouble(pixel, scalarType);
                if (!value.has_value()) {
                    row[x] = 0;
                    continue;
                }
                double adjusted = *value;
                // 只做模态变换（HU 一类的物理标定），**不做 VOI 拉伸**。
                if (slope != 1.0 || intercept != 0.0) adjusted = adjusted * slope + intercept;
                // 钳到 16bit。负值（INT16 + 负 intercept）钳到 0 而不是回绕 ——
                // 回绕会让一个负值变成 60000，在黑度计里读成「几乎全黑」。
                row[x] = quint16(std::min(65535.0, std::max(0.0, adjusted)));
            }
        }

        result.image = decoded;
        result.displaySize = QSize(int(width), int(height));
        result.tags = collectTags(dataset);
        result.monochrome1 = tagString(dataset, gdcm::Tag(0x0028, 0x0004)) ==
                             QStringLiteral("MONOCHROME1");

        // 像素间距：(0028,0030) 优先（探测器实际采样），退化到 (0018,1164)。
        const QString spacingText = tagString(dataset, gdcm::Tag(0x0028, 0x0030));
        PixelSpacing spacing = PixelSpacing::fromDicomString(spacingText);
        if (!spacing.isCalibrated()) {
            spacing = PixelSpacing::fromDicomString(
                tagString(dataset, gdcm::Tag(0x0018, 0x1164)));
        }
        // 两个 Tag 都没有 → 设备缺省 0.0313（见 Dicom源信息）。在这一层兜底，
        // 刻度尺换算 / 历史批量导出等**所有**解码路径就都拿到可用间距了，
        // 不必每个调用方各自兜一次。
        if (!spacing.isCalibrated()) spacing = PixelSpacing::fallbackDefault();
        result.spacing = spacing;

        // 窗宽窗位：(0028,1050) WindowCenter / (0028,1051) WindowWidth。
        // ⚠️ 有些设备窗宽写 0（表示「自动」）—— 那种当作没有，让画布按直方图定。
        const std::optional<double> windowCenter = tagDouble(dataset, gdcm::Tag(0x0028, 0x1050));
        const std::optional<double> windowWidth = tagDouble(dataset, gdcm::Tag(0x0028, 0x1051));
        if (windowCenter.has_value() && windowWidth.has_value() && *windowWidth > 0.0) {
            result.windowLevel = *windowCenter;
            result.windowWidth = *windowWidth;
        }

        weld::Logger::instance().app(
            QStringLiteral("DEBUG"), QString::fromLatin1(kLogger),
            QStringLiteral("16bit 解码 %1：%2×%3 间距=%4")
                .arg(info.fileName())
                .arg(int(width))
                .arg(int(height))
                .arg(spacing.isCalibrated() ? spacing.toDicomString()
                                            : QStringLiteral("未标定")));
        return result;
    }
#endif  // WELD_HAVE_GDCM

    // 非 DICOM：退回 Qt 解码 + 8bit 抬到 16bit。
    // ⚠️ 这种情况下 16bit 是「假的」（只有 256 级），调用方应据
    //    fileFormat 判断能否用于定量测量。
    QImageReader reader(absolutePath);
    reader.setAutoTransform(true);
    const QImage decoded = reader.read();
    if (decoded.isNull()) {
        result.error = QStringLiteral("解码失败：%1").arg(reader.errorString());
        return result;
    }
    result.image = ImageData::fromQImage(decoded);
    result.displaySize = decoded.size();
    // 位图（JPG/PNG/TIFF…）不带物理间距 —— 用设备缺省 0.0313，好过让刻度尺
    // 退化成 px。
    result.spacing = PixelSpacing::fallbackDefault();
    if (result.fileFormat.isEmpty()) {
        result.fileFormat = QString::fromLatin1(weld::kFormatImage);
    }
    return result;
}

QImage decodeThumbnail(const QString& absolutePath, const QSize& target) {
    if (!target.isValid() || target.isEmpty()) return {};

#if WELD_HAVE_GDCM
    // DICOM 走「先降采样再解码」：ImageReader 支持 SetForceOffset，
    // 但更稳的做法是读进来之后自己抽行 —— 大图（5000×2500 射线片）
    // 直接建 16bit 缓冲要 25MB，一个缩略图不值当。
    QFile probe(absolutePath);
    if (probe.open(QIODevice::ReadOnly)) {
        const QByteArray head = probe.read(160);
        probe.close();
        const bool isDicom = sniffFormat(head) == QString::fromLatin1(kFormatDicom) ||
                            isDicomSuffix(QFileInfo(absolutePath).fileName());
        if (isDicom) {
            const RawImage full = decodeRaw(absolutePath);
            if (!full.ok()) return {};

            // 目标倍率：长边对齐。srcW/srcH 用 double 避免 5000×2500
            // 这种大图在 int 乘法上溢出（实际不会，但保持一致）。
            const double scale = std::min(double(target.width()) / full.image.width(),
                                         double(target.height()) / full.image.height());
            if (scale >= 1.0) return {};

            const int outWidth = std::max(1, int(full.image.width() * scale));
            const int outHeight = std::max(1, int(full.image.height() * scale));
            ImageData small = ImageData::create(outWidth, outHeight);
            for (int y = 0; y < outHeight; ++y) {
                const int sy = std::min(full.image.height() - 1, int(y / scale));
                const quint16* src = full.image.scanLine(sy);
                quint16* dst = small.mutableScanLine(y);
                if (src == nullptr || dst == nullptr) continue;
                for (int x = 0; x < outWidth; ++x) {
                    const int sx = std::min(full.image.width() - 1, int(x / scale));
                    dst[x] = src[sx];
                }
            }

            WindowLevelLut lut;
            lut.setDefaultFromImage(small);
            lut.rebuild(lut.defaultWindowWidth(), lut.defaultWindowLevel());
            return lut.apply(small);
        }
    }
#endif

    QImageReader reader(absolutePath);
    reader.setAutoTransform(true);
    const QImage decoded = reader.read();
    if (decoded.isNull()) return {};
    return decoded.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

}  // namespace io
}  // namespace weld::dr