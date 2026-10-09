// 应用配置常量 —— 对应 Python 版的 weldinspector/config.py。
//
// 这里只放「编译期常量与设置项 key」，路径解析逻辑在 paths.h。
// 设置项 key 必须与 Python 版逐字一致：app_setting 表是共用的，
// key 改名会让旧数据读不出来。
#pragma once

#include <QString>
#include <QStringList>
#include <QVariantMap>

namespace weld {

/// ⚠️ **中文常量必须是 QString**，不能是 `const char*`。
///    早先是 `const char*`，调用点用 `kAppName` ——
///    源文件是 UTF-8，fromLatin1 把每个字节当 Latin-1 码点，窗口标题与
///    `--version` 输出全是乱码（"çç©åºè£ç»ç»"），而编译与运行都不报错。
inline const QString kAppName = QStringLiteral("焊缝智能评片系统");
inline constexpr const char* kAppVersion = "1.0.0";

/// 数据目录名。故意用 ASCII —— 部分国产环境对中文路径处理不可靠，
/// 而这个目录经常被脚本和备份工具按名字引用。
inline constexpr const char* kAppSlug = "WeldInspector";

inline constexpr const char* kDbFileName = "weldinspector.db";
inline constexpr const char* kLogDirName = "logs";
inline constexpr const char* kDefaultOnnxName = "weld_detector.onnx";

/// 环境变量名（覆盖数据目录，优先级低于 --data-dir）。
inline constexpr const char* kEnvDataDir = "WELDINSPECTOR_DATA_DIR";

// -- app_setting 的 key（与 Python 版逐字一致）-------------------------------

inline constexpr const char* kKeyDataDir = "data_dir";
inline constexpr const char* kKeyOperator = "operator";
inline constexpr const char* kKeyActiveModel = "active_model_id";
inline constexpr const char* kKeyConfThreshold = "conf_threshold";
inline constexpr const char* kKeyStandardNo = "standard_no";
inline constexpr const char* kKeySettingsId = "settings_id";
inline constexpr const char* kKeyImageType = "image_type";
inline constexpr const char* kKeySourceType = "source_type";
inline constexpr const char* kKeyOnnxPath = "onnx_path";
inline constexpr const char* kKeyPreviewQuality = "preview_quality";
inline constexpr const char* kKeyReviewShowDeleted = "review_show_deleted";
inline constexpr const char* kKeyDetectDevice = "detect_device";

// ⚠️ 这两个**不能**写 inline：只在 config.cpp 里定义了实体，
//    头文件里再标 inline 会在用到它们的 TU 里报「used but never defined」
//    （inline 函数的定义必须对每个使用者可见）。要省重复定义用 constexpr
//    数组或直接定义在头里。
QStringList sourceTypes();
QStringList imageTypes();

/// 首次启动写进 app_setting 的默认值。
QVariantMap defaultSettings();

}  // namespace weld