// 影像测量的设备缺省常量。
//
// ⚠️ **单一定义点**：DR 子系统的 `PixelSpacing`（编在 weldgui）与
//    `Repository`（编在 weldcore）都要用同一个缺省间距，否则「复核页刻度尺」
//    与「判定引擎算出来的 mm」会漂成两个数。所以常量放 core，两边都引它。
//
// ⚠️ core 层：**不得 include <QtWidgets> / GDCM**。
#pragma once

namespace weld {

/// 影像不带物理间距、也未人工标定时使用的设备缺省间距（mm/px）。
///
/// 依据：本机射线源的 (0028,0030) PixelSpacing 恒为 `0.0313\0.0313`
///      （见仓库根的「Dicom源信息.xlsx」）。
///
/// 取值优先级统一为：**人工标定 > DICOM 标签 (0028,0030)/(0018,1164) >
/// 本缺省值**。没有任何一项时也用它，好过让刻度尺退化成 px、让 mm 指标留空。
inline constexpr double kDefaultPixelSpacingMm = 0.0313;

}  // namespace weld
