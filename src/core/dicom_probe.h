#ifndef CORE_DICOM_PROBE_H
#define CORE_DICOM_PROBE_H

#include <QByteArray>

namespace weld {

/// 造一张 8×8、8bit、MONOCHROME2 的最小合规 DICOM（Explicit VR Little Endian），
/// 像素是 0,4,8,…,252 的灰度渐变。
///
/// 用途：`--selftest` 的「压缩 DICOM 解码」项需要一个不依赖外部样本的探针片，
/// 来证明 GDCM 的**读**路径真的能走通（只看库在不在抓不到「编进来了但缺 codec」）。
///
/// ⚠️⚠️ 手写 DICOM 有四个真实的坑，全部实测踩过（GDCM 3.2 + pydicom 交叉验证）。
///    任何改动前先读完下面这段，改完必须重跑 `selftest` 与 `dicomProbeDecodes`
///    两个测试：
///
///  1. **UL 是短 VR**（2 字节长度）。(0002,0000) 组长度若手工拼成 4 字节，
///     整个 meta 从那开始错位 → GDCM 报「NULL Transfer syntax」。
///  2. **补齐字节必须计入长度字段**。DICOM 要求值字段长度为偶数，但长度字段
///     要写**补齐后**的长度。先写长度再补齐 → meta 少算 1 字节，解析器提前停，
///     dataset 从错位处开始。症状同样是「NULL Transfer syntax」，但字节看起来
///     几乎全对，极难定位。
///  3. **(0002,0001) FileMetaInformationVersion 必填**（真实 DICOM 文件都有）。
///  4. **(0008,0018) SOPInstanceUID 必填**，缺了 GDCM 报
///     「No 2,3 and 8,18 element sorry」。
///
/// 另外 (0002,0010) TransferSyntaxUID 与 (0002,0000) 组长度缺一不可：
/// 前者告诉读端怎么解，后者告诉读端 meta 到哪结束。
///
/// 这个函数**刻意不依赖 GDCM 头文件**，所以在没装 GDCM 的机器上也能编译、
/// 也能被测试直接检查字节布局。目标平台的 GDCM 版本不统一
///（UOS V20 / 麒麟 V10 是 2.6，Arch 是 3.2），用字节流而非 GDCM 的 writer
/// 可以避开两代 API 的巨大差异。
QByteArray buildProbeDicom();

/// 与 buildProbeDicom() 相同的探针片，另带像素间距与窗宽窗位：
///   (0028,0030) PixelSpacing = "0.0313\0.0313"
///   (0028,1050) WindowCenter = "32767"
///   (0028,1051) WindowWidth  = "65535"
///
/// 用途：验证 DR 解码器（dr/io/RawDecoder）从 DICOM 里读出间距与窗宽窗位，
/// 供复核页刻度尺换算与窗宽窗位初始化。
///
/// ⚠️ **不能**把这几个 Tag 直接塞进 buildProbeDicom()：core/decode 会按
///    (0028,1050/1051) 做 VOI 拉伸，8bit 输出会被压平，`dicomProbeDecodes`
///    的 0..255 动态范围断言就红了。所以做成独立的第二个探针。
QByteArray buildProbeDicomWithSpacingAndWindowLevel();

/// 与 buildProbeDicom() 相同的探针片，另带 GB18030 中文文本：
///   (0008,0005) SpecificCharacterSet = "GB18030"
///   (0010,A000) PN = 荆州市世纪派创石油机械检测有限公司（GB18030 字节）
///
/// 用途：验证 DR 解码器按 SpecificCharacterSet 转码文本值（否则中文是乱码）。
QByteArray buildProbeDicomWithChineseText();

}  // namespace weld

#endif  // CORE_DICOM_PROBE_H