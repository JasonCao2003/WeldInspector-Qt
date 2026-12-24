#pragma once

#include <QString>
#include <QStringList>
#include <QVariantMap>

namespace weld {

inline const QString kAppName = QStringLiteral("焊缝智能评片系统");
inline constexpr const char* kAppVersion = "1.3.1";

inline constexpr const char* kDbFileName = "weldinspector.db";
inline constexpr const char* kLogDirName = "logs";
inline constexpr const char* kDefaultOnnxName = "aa_clip_best.onnx";

inline constexpr const char* kEnvDataDir = "WELDINSPECTOR_DATA_DIR";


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

// 这两个不能写 inline：只在 config.cpp 里定义了实体
QStringList sourceTypes();
QStringList imageTypes();

// 首次启动写进 app_setting 的默认值
QVariantMap defaultSettings();

}
