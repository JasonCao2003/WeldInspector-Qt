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
// Windows 没有 iconv。字符集转换改用 Win32 代码页 API（见 transcodeToUtf8）。
// NOMINMAX：免得 windows.h 的 min/max 宏破坏下面的 <algorithm> 用法。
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

/// 同上的清洗，但输入已经是 **UTF-8** 字节（字符集转码之后）。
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

/// 把 SpecificCharacterSet（DICOM 的字符集名）映射成 iconv 认识的名字。
///
/// DICOM 用的是 `ISO_IR xxx` 这套编号，iconv 用的是 POSIX 名；而 GB18030 /
/// GBK / UTF-8 这类在 iconv 里同名，直接透传即可。
QByteArray iconvCharsetFor(const QString& dicomCharset) {
    QString name = dicomCharset.trimmed();
    // 码扩展（如 "\ISO 2022 IR 149"）取最后一段当主字符集。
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
    // 其余透传给 iconv（GB18030 / GBK / UTF-8 …），认不出就退化成原样。
    return name.toLatin1();
}

#if defined(_WIN32)
/// iconv 风格的名字 → Windows 代码页。认不出就用系统 ANSI 代码页兜底。
UINT windowsCodePageFor(const QByteArray& iconvName) {
    const QByteArray n = iconvName.toUpper();
    if (n == "UTF-8" || n == "UTF8") return 65001;  // CP_UTF8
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

/// 把 DICOM 原始字节从 fromCharset 转成 UTF-8。失败时原样返回。
QByteArray transcodeToUtf8(const QByteArray& raw, const QByteArray& fromCharset) {
    if (raw.isEmpty()) return raw;

#if defined(_WIN32)
    // Windows：先按源代码页转宽字符，再由宽字符转 UTF-8。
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

    // 目标上限：GB18030 单字最多 4 字节 → UTF-8 最多 3 字节，4 倍足够。
    std::vector<char> out(size_t(raw.size()) * 4 + 16);
    char* in = const_cast<char*>(raw.constData());
    size_t inLeft = size_t(raw.size());
    char* outp = out.data();
    size_t outLeft = out.size();
    const size_t rc = ::iconv(cd, &in, &inLeft, &outp, &outLeft);
    ::iconv_close(cd);
    if (rc == size_t(-1) && outLeft == out.size()) return raw;  // 整段失败
    return QByteArray(out.data(), int(out.size() - outLeft));
#endif
}

/// (0008,0005) SpecificCharacterSet。
QString dicomSpecificCharacterSet(const gdcm::DataSet& dataset) {
    const gdcm::Tag tag(0x0008, 0x0005);
    if (!dataset.FindDataElement(tag)) return {};
    const gdcm::ByteValue* bytes = dataset.GetDataElement(tag).GetByteValue();
    if (bytes == nullptr) return {};
    return QString::fromLatin1(QByteArray(bytes->GetPointer(), int(bytes->GetLength())).trimmed());
}

/// 中文名。取自仓库根的「Dicom源信息.xlsx」；未收录的字段留空。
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

/// VR 的字符串形式（"US" / "DS" / "SQ"…）。
QString vrString(const gdcm::VR& vr) {
    return QString::fromLatin1(gdcm::VR::GetVRString(vr));
}

/// 把元素的原始字节按 **VR** 解码成可读文本。
///
/// ⚠️ 必须按 VR 解。早先一律把 ByteValue 当 Latin-1 文本读，于是
///    (0028,0010) Rows=2492 这种 US 被显示成两个控制字符 —— 界面上就是
///    「¼」这类乱码。数字型 VR 要按元素宽度取值，二进制大块只报长度。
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
    // 定长标量：按元素宽度逐个解，多值用 " / " 连接（与文本多值同款）。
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

    // 二进制大块：只报长度，别把几十 MB 的 PixelData 塞进表格。
    if (vr == QStringLiteral("OB") || vr == QStringLiteral("OW") || vr == QStringLiteral("OF") ||
        vr == QStringLiteral("OD") || vr == QStringLiteral("UN")) {
        if (length > 64)
            return QStringLiteral("length %1 for VR %2 too long to show").arg(length).arg(vr);
        return QString::fromLatin1(QByteArray(raw, length).toHex(' '));
    }
    if (vr == QStringLiteral("SQ")) return QStringLiteral("(序列，%1 字节)").arg(length);

    // 其余按文本（LO / SH / PN / CS / DA / TM / IS / DS / UI / AE / AS / UT / ST…）。
    // ⚠️ 必须按 (0008,0005) SpecificCharacterSet 转码：中文片子的 PN / LO 是
    //    GB18030，直接按 Latin-1 读就是「荆州市…」那种乱码。
    return cleanUtf8Text(transcodeToUtf8(QByteArray(raw, length), charset));
}

/// 抽取**全部** DICOM 元素供 TagViewerDialog 展示。
///
/// ⚠️ 早先这里是一份 24 个 Tag 的白名单（只收评片“真正会看”的字段），
///    文件里的其它字段（StudyInstanceUID、底片编号、私有 Tag…）一律不显示，
///    用户会以为文件里没有。改成遍历整个 dataset：名称查 GDCM 公共字典，
///    值按 VR 解码。
QVariantMap collectTags(const gdcm::DataSet& dataset) {
    QVariantMap tags;
    const gdcm::Dict& dict = gdcm::Global::GetInstance().GetDicts().GetPublicDict();
    // 文本值按这个字符集转码（中文片子通常是 GB18030）。
    const QByteArray charset = iconvCharsetFor(dicomSpecificCharacterSet(dataset));

    for (gdcm::DataSet::ConstIterator it = dataset.Begin(); it != dataset.End(); ++it) {
        const gdcm::DataElement& element = *it;
        const gdcm::Tag tag = element.GetTag();

        const gdcm::VR& vrRef = element.GetVR();
        // 隐式 VR 文件里双 VR（如 US|SS）没法给单值，按 UN 处理。
        const QString vr = vrRef.IsDual() ? QStringLiteral("UN") : vrString(vrRef);

        const char* keyword = dict.GetKeywordFromTag(tag);
        const QString name = (keyword != nullptr && *keyword != '\0')
                                 ? QString::fromLatin1(keyword)
                                 : QStringLiteral("Unknown");

        const QString group = QStringLiteral("%1").arg(tag.GetGroup(), 4, 16, QLatin1Char('0'));
        const QString number = QStringLiteral("%1").arg(tag.GetElement(), 4, 16, QLatin1Char('0'));

        QVariantMap entry;
        // 名称单独放字段：私有 Tag 没有 keyword，用 map 的 key 当名字会撞。
        entry.insert(QStringLiteral("name"), name);
        entry.insert(QStringLiteral("name_zh"),
                     dicomChineseName(tag.GetGroup(), tag.GetElement()));
        entry.insert(QStringLiteral("value"), formatElementValue(element, vr, charset));
        entry.insert(QStringLiteral("group"), group);
        entry.insert(QStringLiteral("element"), number);
        entry.insert(QStringLiteral("vr"), vr);

        // key 用 (Group,Element)：唯一，且字典序 = Tag 序。
        tags.insert(QStringLiteral("%1,%2").arg(group, number), entry);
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
        // ⚠️ **必须传 UTF-8，不能传 toLocal8Bit()。** GDCM 的 SetFileName
        //    形参是 utf8path，Windows 下按 CP_UTF8 转宽字符再开文件；中文
        //    Windows 的 toLocal8Bit() 给的是 GBK 字节，会被当 UTF-8 误读，
        //    路径含中文（原图目录、数据目录、临时目录）时 Read() 直接失败。
        //    详见 core/decode.cpp 里 decodeDicom() 的同款说明。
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