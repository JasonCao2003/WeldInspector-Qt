#include "core/dicom_probe.h"

#include <QList>

namespace weld {
namespace {

// 追加一个 Explicit VR Little Endian 数据元素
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

    QByteArray padded = value;
    if (padded.size() % 2) padded.append(char(kTextVr.contains(vrCode) ? ' ' : '\0'));

    if (kShortVr.contains(vrCode)) {
        const quint16 len = quint16(padded.size());
        out.append(char(len & 0xFF));
        out.append(char((len >> 8) & 0xFF));
    } else {
        out.append(char(0));
        out.append(char(0));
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

    static const char kSopClass[] = "1.2.840.10008.5.1.4.1.1.7";
    static const char kSopInstance[] = "1.2.826.0.1.3680043.9.7.1.1";
    static const char kExplicitVrLe[] = "1.2.840.10008.1.2.1";
    static const char kImplementation[] = "1.2.826.0.1.3680043.9.7.1";

    QByteArray metaBody;
    appendElement(metaBody, 0x0002, 0x0001, "OB", QByteArray::fromHex("0001"));
    appendElement(metaBody, 0x0002, 0x0002, "UI", QByteArray(kSopClass) + '\0');
    appendElement(metaBody, 0x0002, 0x0003, "UI", QByteArray(kSopInstance) + '\0');
    appendElement(metaBody, 0x0002, 0x0010, "UI", QByteArray(kExplicitVrLe) + '\0');
    appendElement(metaBody, 0x0002, 0x0012, "UI", QByteArray(kImplementation) + '\0');
    appendElement(metaBody, 0x0002, 0x0013, "SH", "WELDINSPI");

    QByteArray metaLengthValue;
    const quint32 metaLength = quint32(metaBody.size());
    metaLengthValue.append(char(metaLength & 0xFF));
    metaLengthValue.append(char((metaLength >> 8) & 0xFF));
    metaLengthValue.append(char((metaLength >> 16) & 0xFF));
    metaLengthValue.append(char((metaLength >> 24) & 0xFF));
    QByteArray meta;
    appendElement(meta, 0x0002, 0x0000, "UL", metaLengthValue);
    meta.append(metaBody);

    QByteArray dataSet;
    if (withChinese) appendElement(dataSet, 0x0008, 0x0005, "CS", "GB18030");
    appendElement(dataSet, 0x0008, 0x0016, "UI", QByteArray(kSopClass) + '\0');
    appendElement(dataSet, 0x0008, 0x0018, "UI", QByteArray(kSopInstance) + '\0');
    appendElement(dataSet, 0x0008, 0x0060, "CS", "OT");
    if (withChinese) {
        appendElement(dataSet, 0x0010, 0xA000, "PN",
                      QByteArray::fromHex("bea3d6ddcad0cac0bccdc5c9b4b4caafd3cdbbfad0b5bce"
                                          "cb2e2d3d0cfdeb9abcbbe"));
    }
    appendElement(dataSet, 0x0028, 0x0002, "US", shortValue(1));
    appendElement(dataSet, 0x0028, 0x0004, "CS", "MONOCHROME2");
    appendElement(dataSet, 0x0028, 0x0010, "US", shortValue(8));
    appendElement(dataSet, 0x0028, 0x0011, "US", shortValue(8));
    if (withSpacingAndWindowLevel) {
        appendElement(dataSet, 0x0028, 0x0030, "DS", "0.0313\\0.0313");
    }
    appendElement(dataSet, 0x0028, 0x0100, "US", shortValue(8));
    appendElement(dataSet, 0x0028, 0x0101, "US", shortValue(8));
    appendElement(dataSet, 0x0028, 0x0102, "US", shortValue(7));
    appendElement(dataSet, 0x0028, 0x0103, "US", shortValue(0));
    if (withSpacingAndWindowLevel) {
        appendElement(dataSet, 0x0028, 0x1050, "DS", "32767");
        appendElement(dataSet, 0x0028, 0x1051, "DS", "65535");
    }
    appendElement(dataSet, 0x7FE0, 0x0010, "OW", pixels);

    QByteArray dcm(128, '\0');
    dcm.append("DICM", 4);
    dcm.append(meta);
    dcm.append(dataSet);
    return dcm;
}

}

QByteArray buildProbeDicom() { return buildProbeDicomImpl(false, false); }

QByteArray buildProbeDicomWithSpacingAndWindowLevel() { return buildProbeDicomImpl(true, false); }

QByteArray buildProbeDicomWithChineseText() { return buildProbeDicomImpl(false, true); }

}