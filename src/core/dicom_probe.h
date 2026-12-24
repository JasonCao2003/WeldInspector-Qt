#ifndef CORE_DICOM_PROBE_H
#define CORE_DICOM_PROBE_H

#include <QByteArray>

namespace weld {

// 造一张 8×8、8bit、MONOCHROME2 的最小合规 DICOM（Explicit VR Little Endian）
QByteArray buildProbeDicom();

// 与 buildProbeDicom() 相同的探针片，另带像素间距与窗宽窗位
QByteArray buildProbeDicomWithSpacingAndWindowLevel();

// 与 buildProbeDicom() 相同的探针片，另带 GB18030 中文文本
QByteArray buildProbeDicomWithChineseText();

}

#endif