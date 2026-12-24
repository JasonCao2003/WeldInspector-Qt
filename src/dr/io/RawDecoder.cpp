#include "dr/io/RawDecoder.h"

#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QStringList>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <iconv.h>
#endif

#include "app/logging.h"
#include "core/decode.h"
#include "dr/core/WindowLevelLut.h"

#if WELD_HAVE_GDCM

#include <gdcmConfigure.h>
#if defined(GDCM_MAJOR_VERSION) && GDCM_MAJOR_VERSION >= 3
#define DR_GDCM_V3 1
#else
#define DR_GDCM_V3 0
#endif

#include <gdcmByteValue.h>
#include <gdcmDataElement.h>
#include <gdcmDataSet.h>
#include <gdcmDicts.h>
#include <gdcmFile.h>
#include <gdcmGlobal.h>
#include <gdcmImage.h>
#include <gdcmImageHelper.h>
#include <gdcmImageReader.h>
#include <gdcmString.h>
#include <gdcmTag.h>
#include <gdcmVR.h>
#include <gdcmValue.h>
#if DR_GDCM_V3
#include <gdcmPixelFormat.h>
namespace weld {
namespace dr {
namespace io {
namespace gdcmcompat {
using ScalarType = ::gdcm::PixelFormat::ScalarType;
}
}
}
}
#define DR_GDCM_SCALARTYPE ::weld::dr::io::gdcmcompat::ScalarType
#define DR_GDCM_PIXELTYPE8 ::gdcm::PixelFormat::ScalarType
#else
#define DR_GDCM_SCALARTYPE ::gdcm::ScalarType
#define DR_GDCM_PIXELTYPE8 ::gdcm::PixelType
#endif

#endif

namespace weld::dr {
namespace io {

// 按扩展名判断是否 DICOM（快筛）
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

// DICOM 文本值的清洗：去尾空格、截断到 NUL、反斜杠多值拼成 " / "
QString normalizeDicomText(const QByteArray& raw) {
    QByteArray bytes = raw;
    const int nul = bytes.indexOf('\0');
    if (nul >= 0) bytes.truncate(nul);

    QString text = QString::fromLatin1(bytes).trimmed();
    if (text.isEmpty()) return {};

    if (text.contains(QLatin1Char('\\'))) {
        QStringList parts = text.split(QLatin1Char('\\'));
        parts.removeAll(QString());
        text = parts.join(QStringLiteral(" / "));
    }
    return text;
}

// 同上的清洗，但输入已经是 UTF-8 字节（字符集转码之后）
QString cleanUtf8Text(const QByteArray& raw) {
    QByteArray bytes = raw;
    const int nul = bytes.indexOf('\0');
    if (nul >= 0) bytes.truncate(nul);

    QString text = QString::fromUtf8(bytes).trimmed();
    if (text.isEmpty()) return {};
    if (text.contains(QLatin1Char('\\'))) {
        QStringList parts = text.split(QLatin1Char('\\'));
        parts.removeAll(QString());
        text = parts.join(QStringLiteral(" / "));
    }
    return text;
}

// 把 SpecificCharacterSet（DICOM 的字符集名）映射成 iconv 认识的名字
QByteArray iconvCharsetFor(const QString& dicomCharset) {
    QString name = dicomCharset.trimmed();
    if (name.contains(QLatin1Char('\\'))) name = name.split(QLatin1Char('\\')).last().trimmed();
    if (name.isEmpty() || name == QStringLiteral("ISO_IR 6")) return "ISO-8859-1";

    static const QHash<QString, QByteArray> kMap = {
        {QStringLiteral("ISO_IR 100"), "ISO-8859-1"},
        {QStringLiteral("ISO_IR 101"), "ISO-8859-2"},
        {QStringLiteral("ISO_IR 109"), "ISO-8859-3"},
        {QStringLiteral("ISO_IR 110"), "ISO-8859-4"},
        {QStringLiteral("ISO_IR 144"), "ISO-8859-5"},
        {QStringLiteral("ISO_IR 127"), "ISO-8859-6"},
        {QStringLiteral("ISO_IR 126"), "ISO-8859-7"},
        {QStringLiteral("ISO_IR 138"), "ISO-8859-8"},
        {QStringLiteral("ISO_IR 148"), "ISO-8859-9"},
        {QStringLiteral("ISO_IR 166"), "TIS-620"},
        {QStringLiteral("ISO_IR 192"), "UTF-8"},
        {QStringLiteral("ISO_IR 58"), "GB2312"},
        {QStringLiteral("ISO_IR 13"), "SHIFT_JIS"},
    };
    const auto it = kMap.constFind(name);
    if (it != kMap.constEnd()) return it.value();
    return name.toLatin1();
}

#if defined(_WIN32)
// iconv 风格的名字 → Windows 代码页
UINT windowsCodePageFor(const QByteArray& iconvName) {
    const QByteArray n = iconvName.toUpper();
    if (n == "UTF-8" || n == "UTF8") return 65001;
    if (n == "UTF-16" || n == "UTF-16LE") return 1200;
    if (n == "UTF-16BE") return 1201;
    if (n == "GB18030") return 54936;
    if (n == "GBK" || n == "GB2312" || n == "CP936") return 936;
    if (n == "SHIFT_JIS" || n == "SHIFT-JIS" || n == "SJIS") return 932;
    if (n == "TIS-620" || n == "TIS620") return 874;
    if (n == "ISO-8859-1" || n == "LATIN1") return 28591;
    if (n == "ISO-8859-2") return 28592;
    if (n == "ISO-8859-3") return 28593;
    if (n == "ISO-8859-4") return 28594;
    if (n == "ISO-8859-5") return 28595;
    if (n == "ISO-8859-6") return 28596;
    if (n == "ISO-8859-7") return 28597;
    if (n == "ISO-8859-8") return 28598;
    if (n == "ISO-8859-9") return 28599;
    return CP_ACP;
}
#endif

// 把 DICOM 原始字节从 fromCharset 转成 UTF-8
QByteArray transcodeToUtf8(const QByteArray& raw, const QByteArray& fromCharset) {
    if (raw.isEmpty()) return raw;

#if defined(_WIN32)
    const UINT cp = windowsCodePageFor(fromCharset);
    const int inLen = int(raw.size());
    const int wideLen = MultiByteToWideChar(cp, 0, raw.constData(), inLen, nullptr, 0);
    if (wideLen <= 0) return raw;
    std::vector<wchar_t> wideBuf(static_cast<size_t>(wideLen));
    MultiByteToWideChar(cp, 0, raw.constData(), inLen, wideBuf.data(), wideLen);
    const int utf8Len =
        WideCharToMultiByte(CP_UTF8, 0, wideBuf.data(), wideLen, nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) return raw;
    QByteArray out;
    out.resize(utf8Len);
    WideCharToMultiByte(CP_UTF8, 0, wideBuf.data(), wideLen, out.data(), utf8Len, nullptr, nullptr);
    return out;
#else
    iconv_t cd = ::iconv_open("UTF-8", fromCharset.constData());
    if (cd == (iconv_t)-1) return raw;

    std::vector<char> out(size_t(raw.size()) * 4 + 16);
    char* in = const_cast<char*>(raw.constData());
    size_t inLeft = size_t(raw.size());
    char* outp = out.data();
    size_t outLeft = out.size();
    const size_t rc = ::iconv(cd, &in, &inLeft, &outp, &outLeft);
    ::iconv_close(cd);
    if (rc == size_t(-1) && outLeft == out.size()) return raw;
    return QByteArray(out.data(), int(out.size() - outLeft));
#endif
}

// (0008,0005) SpecificCharacterSet
QString dicomSpecificCharacterSet(const gdcm::DataSet& dataset) {
    const gdcm::Tag tag(0x0008, 0x0005);
    if (!dataset.FindDataElement(tag)) return {};
    const gdcm::ByteValue* bytes = dataset.GetDataElement(tag).GetByteValue();
    if (bytes == nullptr) return {};
    return QString::fromLatin1(QByteArray(bytes->GetPointer(), int(bytes->GetLength())).trimmed());
}

// 中文名
QString dicomChineseName(unsigned group, unsigned element) {
    static const QHash<quint32, QString> kNames = {
        {0x00080005u, QStringLiteral("特定字符集")},
        {0x00080016u, QStringLiteral("服务对象对特有标识符")},
        {0x00080018u, QStringLiteral("服务对象对实例特有标识符")},
        {0x00080020u, QStringLiteral("检测日期")},
        {0x00080021u, QStringLiteral("扫描文件生成日期")},
        {0x00080030u, QStringLiteral("检测时间")},
        {0x00080050u, QStringLiteral("登记号")},
        {0x00080060u, QStringLiteral("模态")},
        {0x00080064u, QStringLiteral("转换类型")},
        {0x00080070u, QStringLiteral("扫描仪制造商名称")},
        {0x00080080u, QStringLiteral("扫描仪使用商名称")},
        {0x00081070u, QStringLiteral("扫描仪人员姓名")},
        {0x00100010u, QStringLiteral("环焊缝编号")},
        {0x00100020u, QStringLiteral("底片编号")},
        {0x00102160u, QStringLiteral("管道材质")},
        {0x0010a000u, QStringLiteral("项目名称/管线名称")},
        {0x0010a002u, QStringLiteral("施工标段")},
        {0x00140030u, QStringLiteral("管道壁厚")},
        {0x00140032u, QStringLiteral("管道直径")},
        {0x0020000Du, QStringLiteral("系统产生的专有研究ID")},
        {0x0020000Eu, QStringLiteral("序列个案特有标识符")},
        {0x00200011u, QStringLiteral("序列编号")},
        {0x00200013u, QStringLiteral("实例编号")},
        {0x00280002u, QStringLiteral("每个像素通道数")},
        {0x00280004u, QStringLiteral("光度表示")},
        {0x00280008u, QStringLiteral("帧序号")},
        {0x00280010u, QStringLiteral("图像行数")},
        {0x00280011u, QStringLiteral("图像列数")},
        {0x00280030u, QStringLiteral("像素间距")},
        {0x00280100u, QStringLiteral("分配位数")},
        {0x00280101u, QStringLiteral("存储位数")},
        {0x00280102u, QStringLiteral("高位")},
        {0x00280103u, QStringLiteral("像素表示")},
        {0x00280106u, QStringLiteral("图像像素最小值")},
        {0x00280107u, QStringLiteral("图像像素最大值")},
        {0x00281050u, QStringLiteral("窗位")},
        {0x00281051u, QStringLiteral("窗宽")},
        {0x23332001u, QStringLiteral("校验信息")},
    };
    return kNames.value((quint32(group) << 16) | quint32(element), QString());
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

// 按标量类型把一个源像素取成 double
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

// VR 的字符串形式（"US" / "DS" / "SQ"…）
QString vrString(const gdcm::VR& vr) {
    return QString::fromLatin1(gdcm::VR::GetVRString(vr));
}

// 把元素的原始字节按 VR 解码成可读文本
QString formatElementValue(const gdcm::DataElement& element, const QString& vr,
                           const QByteArray& charset) {
    const gdcm::ByteValue* bytes = element.GetByteValue();
    if (bytes == nullptr || bytes->GetLength() == 0) return {};
    const char* raw = bytes->GetPointer();
    const int length = int(bytes->GetLength());

    const auto le16 = [raw](int off) {
        return quint16(quint8(raw[off])) | (quint16(quint8(raw[off + 1])) << 8);
    };
    const auto le32 = [raw](int off) {
        return quint32(quint8(raw[off])) | (quint32(quint8(raw[off + 1])) << 8) |
               (quint32(quint8(raw[off + 2])) << 16) | (quint32(quint8(raw[off + 3])) << 24);
    };
    const auto scalars = [length](int width, const auto& one) {
        QStringList parts;
        for (int off = 0; off + width <= length; off += width) parts << one(off);
        return parts.join(QStringLiteral(" / "));
    };

    if (vr == QStringLiteral("US"))
        return scalars(2, [&](int o) { return QString::number(le16(o)); });
    if (vr == QStringLiteral("SS"))
        return scalars(2, [&](int o) { return QString::number(qint16(le16(o))); });
    if (vr == QStringLiteral("UL"))
        return scalars(4, [&](int o) { return QString::number(le32(o)); });
    if (vr == QStringLiteral("SL"))
        return scalars(4, [&](int o) { return QString::number(qint32(le32(o))); });
    if (vr == QStringLiteral("AT")) {
        return scalars(4, [&](int o) {
            return QStringLiteral("(%1,%2)")
                .arg(le16(o), 4, 16, QLatin1Char('0'))
                .arg(le16(o + 2), 4, 16, QLatin1Char('0'));
        });
    }
    if (vr == QStringLiteral("FL")) {
        return scalars(4, [&](int o) {
            float f = 0.0f;
            const quint32 bits = le32(o);
            std::memcpy(&f, &bits, 4);
            return QString::number(double(f));
        });
    }
    if (vr == QStringLiteral("FD")) {
        return scalars(8, [&](int o) {
            quint64 bits = 0;
            for (int i = 7; i >= 0; --i) bits = (bits << 8) | quint8(raw[o + i]);
            double d = 0.0;
            std::memcpy(&d, &bits, 8);
            return QString::number(d);
        });
    }

    if (vr == QStringLiteral("OB") || vr == QStringLiteral("OW") || vr == QStringLiteral("OF") ||
        vr == QStringLiteral("OD") || vr == QStringLiteral("UN")) {
        if (length > 64)
            return QStringLiteral("length %1 for VR %2 too long to show").arg(length).arg(vr);
        return QString::fromLatin1(QByteArray(raw, length).toHex(' '));
    }
    if (vr == QStringLiteral("SQ")) return QStringLiteral("(序列，%1 字节)").arg(length);

    return cleanUtf8Text(transcodeToUtf8(QByteArray(raw, length), charset));
}

// 抽取全部 DICOM 元素供 TagViewerDialog 展示
QVariantMap collectTags(const gdcm::DataSet& dataset) {
    QVariantMap tags;
    const gdcm::Dict& dict = gdcm::Global::GetInstance().GetDicts().GetPublicDict();
    const QByteArray charset = iconvCharsetFor(dicomSpecificCharacterSet(dataset));

    for (gdcm::DataSet::ConstIterator it = dataset.Begin(); it != dataset.End(); ++it) {
        const gdcm::DataElement& element = *it;
        const gdcm::Tag tag = element.GetTag();

        const gdcm::VR& vrRef = element.GetVR();
        const QString vr = vrRef.IsDual() ? QStringLiteral("UN") : vrString(vrRef);

        const char* keyword = dict.GetKeywordFromTag(tag);
        const QString name = (keyword != nullptr && *keyword != '\0')
                                 ? QString::fromLatin1(keyword)
                                 : QStringLiteral("Unknown");

        const QString group = QStringLiteral("%1").arg(tag.GetGroup(), 4, 16, QLatin1Char('0'));
        const QString number = QStringLiteral("%1").arg(tag.GetElement(), 4, 16, QLatin1Char('0'));

        QVariantMap entry;
        entry.insert(QStringLiteral("name"), name);
        entry.insert(QStringLiteral("name_zh"),
                     dicomChineseName(tag.GetGroup(), tag.GetElement()));
        entry.insert(QStringLiteral("value"), formatElementValue(element, vr, charset));
        entry.insert(QStringLiteral("group"), group);
        entry.insert(QStringLiteral("element"), number);
        entry.insert(QStringLiteral("vr"), vr);

        tags.insert(QStringLiteral("%1,%2").arg(group, number), entry);
    }
    return tags;
}

#endif

}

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
        reader.SetFileName(info.absoluteFilePath().toUtf8().constData());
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

        const size_t rowBytes = size_t(width) * components * bytesPerPixel;
        const size_t frameBytes = rowBytes * size_t(height);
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
                if (slope != 1.0 || intercept != 0.0) adjusted = adjusted * slope + intercept;
                row[x] = quint16(std::min(65535.0, std::max(0.0, adjusted)));
            }
        }

        result.image = decoded;
        result.displaySize = QSize(int(width), int(height));
        result.tags = collectTags(dataset);
        result.monochrome1 = tagString(dataset, gdcm::Tag(0x0028, 0x0004)) ==
                             QStringLiteral("MONOCHROME1");

        const QString spacingText = tagString(dataset, gdcm::Tag(0x0028, 0x0030));
        PixelSpacing spacing = PixelSpacing::fromDicomString(spacingText);
        if (!spacing.isCalibrated()) {
            spacing = PixelSpacing::fromDicomString(
                tagString(dataset, gdcm::Tag(0x0018, 0x1164)));
        }
        if (!spacing.isCalibrated()) spacing = PixelSpacing::fallbackDefault();
        result.spacing = spacing;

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
#endif

    QImageReader reader(absolutePath);
    reader.setAutoTransform(true);
    const QImage decoded = reader.read();
    if (decoded.isNull()) {
        result.error = QStringLiteral("解码失败：%1").arg(reader.errorString());
        return result;
    }
    result.image = ImageData::fromQImage(decoded);
    result.displaySize = decoded.size();
    result.spacing = PixelSpacing::fallbackDefault();
    if (result.fileFormat.isEmpty()) {
        result.fileFormat = QString::fromLatin1(weld::kFormatImage);
    }
    return result;
}

QImage decodeThumbnail(const QString& absolutePath, const QSize& target) {
    if (!target.isValid() || target.isEmpty()) return {};

#if WELD_HAVE_GDCM
    QFile probe(absolutePath);
    if (probe.open(QIODevice::ReadOnly)) {
        const QByteArray head = probe.read(160);
        probe.close();
        const bool isDicom = sniffFormat(head) == QString::fromLatin1(kFormatDicom) ||
                            isDicomSuffix(QFileInfo(absolutePath).fileName());
        if (isDicom) {
            const RawImage full = decodeRaw(absolutePath);
            if (!full.ok()) return {};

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

}
}