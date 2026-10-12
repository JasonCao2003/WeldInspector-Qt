#include "core/dicom_probe.h"

#include <QList>

namespace weld {
namespace {

/// 追加一个 Explicit VR Little Endian 数据元素。
///
/// ⚠️ 两个必须做对的地方（都是实测踩出来的）：
///   * 长度字段必须是**补齐之后**的长度；
///   * UL / US / UI / SH 等是**短 VR**（2 字节长度），只有
///     OB / OW / OF / SQ / UT / UN 走「2 字节保留 + 4 字节长度」。
void appendElement(QByteArray& out, quint16 group, quint16 element, const char* vr,
                   const QByteArray& value) {
    out.append(char(group & 0xFF));
    out.append(char((group >> 8) & 0xFF));
    out.append(char(element & 0xFF));
    out.append(char((element >> 8) & 0xFF));
    out.append(char(vr[0]));
    out.append(char(vr[1]));

    static const QList<QByteArray> kShortVr = {
        "AE", "AS", "AT", "CS", "DA", "DS", "DT", "FL", "FD", "IS", "LO", "LT",
        "PN", "SH", "SL", "SS", "ST", "TM", "UI", "UL", "US"};
    static const QList<QByteArray> kTextVr = {
        "AE", "AS", "CS", "DA", "DS", "DT", "IS", "LO", "LT", "PN", "SH", "ST",
        "TM", "UI", "UR", "UT"};
    const QByteArray vrCode(vr, 2);

    // DICOM：所有值字段长度必须为偶数。文本类补空格，其余补 NUL。
    QByteArray padded = value;
    if (padded.size() % 2) padded.append(char(kTextVr.contains(vrCode) ? ' ' : '\0'));

    if (kShortVr.contains(vrCode)) {
        const quint16 len = quint16(padded.size());
        out.append(char(len & 0xFF));
        out.append(char((len >> 8) & 0xFF));
    } else {
        out.append(char(0));
        out.append(char(0)); // reserved
        const quint32 len = quint32(padded.size());
        out.append(char(len & 0xFF));
        out.append(char((len >> 8) & 0xFF));
        out.append(char((len >> 16) & 0xFF));
        out.append(char((len >> 24) & 0xFF));
    }
    out.append(padded);
}

QByteArray shortValue(quint16 value) {
    QByteArray out;
    out.append(char(value & 0xFF));
    out.append(char((value >> 8) & 0xFF));
    return out;
}

QByteArray buildProbeDicomImpl(bool withSpacingAndWindowLevel, bool withChinese) {
    QByteArray pixels;
    for (int i = 0; i < 64; ++i) pixels.append(char(i * 4));

    static const char kSopClass[] = "1.2.840.10008.5.1.4.1.1.7"; // Secondary Capture
    static const char kSopInstance[] = "1.2.826.0.1.3680043.9.7.1.1";
    static const char kExplicitVrLe[] = "1.2.840.10008.1.2.1";
    static const char kImplementation[] = "1.2.826.0.1.3680043.9.7.1";

    // ---- File Meta Information（group 0002）----
    QByteArray metaBody;
    appendElement(metaBody, 0x0002, 0x0001, "OB", QByteArray::fromHex("0001"));
    appendElement(metaBody, 0x0002, 0x0002, "UI", QByteArray(kSopClass) + '\0');
    appendElement(metaBody, 0x0002, 0x0003, "UI", QByteArray(kSopInstance) + '\0');
    appendElement(metaBody, 0x0002, 0x0010, "UI", QByteArray(kExplicitVrLe) + '\0');
    appendElement(metaBody, 0x0002, 0x0012, "UI", QByteArray(kImplementation) + '\0');
    appendElement(metaBody, 0x0002, 0x0013, "SH", "WELDINSPI");

    // (0002,0000) 组长度 = 其后所有 0002 元素字节数（不含自己）。
    // ⚠️ 必须走 appendElement（UL 是短 VR），手工拼会写成 4 字节长度。
    QByteArray metaLengthValue;
    const quint32 metaLength = quint32(metaBody.size());
    metaLengthValue.append(char(metaLength & 0xFF));
    metaLengthValue.append(char((metaLength >> 8) & 0xFF));
    metaLengthValue.append(char((metaLength >> 16) & 0xFF));
    metaLengthValue.append(char((metaLength >> 24) & 0xFF));
    QByteArray meta;
    appendElement(meta, 0x0002, 0x0000, "UL", metaLengthValue);
    meta.append(metaBody);

    // ---- Data Set ----
    QByteArray dataSet;
    // (0008,0005) SpecificCharacterSet 必须是 group 0008 的第一个元素。
    if (withChinese) appendElement(dataSet, 0x0008, 0x0005, "CS", "GB18030");
    appendElement(dataSet, 0x0008, 0x0016, "UI", QByteArray(kSopClass) + '\0');
    appendElement(dataSet, 0x0008, 0x0018, "UI", QByteArray(kSopInstance) + '\0');
    appendElement(dataSet, 0x0008, 0x0060, "CS", "OT");
    if (withChinese) {
        // (0010,A000) PN：GB18030 字节的「荆州市世纪派创石油机械检测有限公司」。
        appendElement(dataSet, 0x0010, 0xA000, "PN",
                      QByteArray::fromHex("bea3d6ddcad0cac0bccdc5c9b4b4caafd3cdbbfad0b5bce"
                                          "cb2e2d3d0cfdeb9abcbbe"));
    }
    appendElement(dataSet, 0x0028, 0x0002, "US", shortValue(1)); // SamplesPerPixel
    appendElement(dataSet, 0x0028, 0x0004, "CS", "MONOCHROME2");
    appendElement(dataSet, 0x0028, 0x0010, "US", shortValue(8)); // Rows
    appendElement(dataSet, 0x0028, 0x0011, "US", shortValue(8)); // Columns
    // (0028,0030) 必须排在 (0028,0011) 之后、(0028,0100) 之前（DICOM 要求升序）。
    if (withSpacingAndWindowLevel) {
        appendElement(dataSet, 0x0028, 0x0030, "DS", "0.0313\\0.0313"); // PixelSpacing
    }
    appendElement(dataSet, 0x0028, 0x0100, "US", shortValue(8)); // BitsAllocated
    appendElement(dataSet, 0x0028, 0x0101, "US", shortValue(8)); // BitsStored
    appendElement(dataSet, 0x0028, 0x0102, "US", shortValue(7)); // HighBit
    appendElement(dataSet, 0x0028, 0x0103, "US", shortValue(0)); // PixelRepresentation
    if (withSpacingAndWindowLevel) {
        appendElement(dataSet, 0x0028, 0x1050, "DS", "32767"); // WindowCenter（= 窗位）
        appendElement(dataSet, 0x0028, 0x1051, "DS", "65535"); // WindowWidth
    }
    appendElement(dataSet, 0x7FE0, 0x0010, "OW", pixels);

    QByteArray dcm(128, '\0'); // Preamble
    dcm.append("DICM", 4);
    dcm.append(meta);
    dcm.append(dataSet);
    return dcm;
}

}  // namespace

QByteArray buildProbeDicom() { return buildProbeDicomImpl(false, false); }

QByteArray buildProbeDicomWithSpacingAndWindowLevel() { return buildProbeDicomImpl(true, false); }

QByteArray buildProbeDicomWithChineseText() { return buildProbeDicomImpl(false, true); }

}  // namespace weld