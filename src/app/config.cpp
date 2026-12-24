#include "app/config.h"

namespace weld {

// 返回可选的来源类型列表
QStringList sourceTypes() {
    return {"人工上传", "数据集", "现场采集", "扫描设备", "批量导入"};
}

// 返回可选的影像类型列表
QStringList imageTypes() {
    return {"X-RAY", "DR", "工业CT", "超声"};
}

// 返回应用设置的默认键值表
QVariantMap defaultSettings() {
    return {
        {QString::fromLatin1(kKeyOperator), QStringLiteral("评片员")},
        {QString::fromLatin1(kKeyOnnxPath), QString::fromLatin1(kDefaultOnnxName)},
        {QString::fromLatin1(kKeyConfThreshold), 0.25},
        {QString::fromLatin1(kKeyPreviewQuality), 90},
        {QString::fromLatin1(kKeyReviewShowDeleted), false},
        {QString::fromLatin1(kKeyDetectDevice), QStringLiteral("auto")},
        {QString::fromLatin1(kKeyImageType), QStringLiteral("X-RAY")},
        {QString::fromLatin1(kKeySourceType), QStringLiteral("人工上传")},
        {QString::fromLatin1(kKeyStandardNo), QString()},
        {QString::fromLatin1(kKeySettingsId), 0},
    };
}

}