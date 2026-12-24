#pragma once

#include <QImage>
#include <QMap>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

#include <array>
#include <map>
#include <optional>

#include "core/infer.h"
#include "core/rules.h"
#include "db/database.h"

namespace weld {

inline constexpr const char* STATUS_PENDING = "pending";
inline constexpr const char* STATUS_DETECTING = "detecting";
inline constexpr const char* STATUS_COMPLETED = "completed";
inline constexpr const char* STATUS_FAILED = "failed";
inline constexpr const char* STATUS_REVIEWED = "reviewed";

inline constexpr const char* STATUS_FINISHED_ALIAS = "finished";

inline constexpr const char* FINISHED_STATUSES[] = {STATUS_COMPLETED, STATUS_REVIEWED};

inline constexpr const char* SOURCE_AI = "AI";
inline constexpr const char* SOURCE_MANUAL = "MANUAL";
inline constexpr const char* SOURCE_REVIEW = "REVIEW";

inline constexpr const char* DEFECT_ACTIVE = "ACTIVE";
inline constexpr const char* DEFECT_DELETED = "DELETED";

inline const QString SOURCE_TYPE_DEFAULT = QStringLiteral("人工上传");

inline constexpr const char* CHANGE_ADD = "ADD";
inline constexpr const char* CHANGE_DELETE = "DELETE";
inline constexpr const char* CHANGE_RESTORE = "RESTORE";
inline constexpr const char* CHANGE_CLASS = "CLASS";
inline constexpr const char* CHANGE_LEVEL = "LEVEL";
inline constexpr const char* CHANGE_BOUND = "BOUND";
inline constexpr const char* CHANGE_NOTE = "NOTE";
inline constexpr const char* CHANGE_SOURCE = "SOURCE";

inline constexpr const char* ACTION_MODIFY = "MODIFY";

inline constexpr const char* REGION_WELD = "WELD";
inline constexpr const char* REGION_ROI = "ROI";
inline constexpr const char* REGION_IQI = "IQI";

inline constexpr const char* SUBDIR_IMAGES = "images";
inline constexpr const char* SUBDIR_PREVIEWS = "previews";

inline constexpr int PREVIEW_MAX_BYTES = 6 * 1024 * 1024;
inline constexpr int PREVIEW_MIN_QUALITY = 70;
inline constexpr int PREVIEW_QUALITY_STEP = 5;

struct LabelEntry {
    const char* key;
    const char* label;
};

inline constexpr std::array<LabelEntry, 5> kStatusLabels = {{
    {STATUS_PENDING, "待处理"},
    {STATUS_DETECTING, "检测中"},
    {STATUS_COMPLETED, "已完成"},
    {STATUS_FAILED, "失败"},
    {STATUS_REVIEWED, "已复核"},
}};

inline constexpr std::array<LabelEntry, 8> kChangeLabels = {{
    {CHANGE_ADD, "新增"},
    {CHANGE_DELETE, "删除"},
    {CHANGE_RESTORE, "恢复"},
    {CHANGE_CLASS, "改类型"},
    {CHANGE_LEVEL, "改级别"},
    {CHANGE_BOUND, "改框"},
    {CHANGE_NOTE, "备注"},
    {CHANGE_SOURCE, "改来源"},
}};

inline constexpr std::array<LabelEntry, 3> kRegionLabels = {{
    {REGION_WELD, "焊缝区"},
    {REGION_ROI, "有效区"},
    {REGION_IQI, "像质计"},
}};

// 未知值原样返回（前端会显示原始串，便于发现脏数据）
QString statusLabel(const QString& status);
QString changeLabel(const QString& changeType);
QString regionLabel(const QString& regionType);

// 缺陷来源显示名：AI / 人工 / 复核
QString sourceLabel(const QString& source);



struct DefectBox {
    double xMin = 0.0;
    double yMin = 0.0;
    double xMax = 0.0;
    double yMax = 0.0;

    bool operator==(const DefectBox& other) const {
        return xMin == other.xMin && yMin == other.yMin && xMax == other.xMax &&
               yMax == other.yMax;
    }
    bool operator!=(const DefectBox& other) const { return !(*this == other); }
};

struct NewImage {
    QString fileName;
    QString filePath;
    QString fileFormat;
    std::optional<qint64> fileSize;
    std::optional<int> width;
    std::optional<int> height;
    QString imageType;
    QString sourceType = SOURCE_TYPE_DEFAULT;
    QVariantMap metadata;
    std::optional<qint64> modelId;
    QString modelVersion;
    std::optional<double> confThreshold;
    QString standardNo;
    std::optional<qint64> settingsId;
    QString operatorName;
    QString status = QString::fromLatin1(STATUS_PENDING);
    QString remark;
};

struct StoredFile {
    QString relativePath;
    qint64 size = 0;
};

struct JudgementResult {
    QVector<QVariantMap> defects;
    QString grade;
};

class Repository {
public:
    // 会顺带创建 data/images 与 data/previews（幂等）
    Repository(Database& db, const QString& dataDir);

    Repository(const Repository&) = delete;
    Repository& operator=(const Repository&) = delete;

    Database& db() { return db_; }
    const QString& dataDir() const { return dataDir_; }
    QString imagesDir() const { return imagesDir_; }
    QString previewsDir() const { return previewsDir_; }


    // 把模型的 classNames 同步进 defect_class
    void syncDefectClasses(const QStringList& classNames, bool replace = false);

    QVector<QVariantMap> listDefectClasses(bool onlyEnabled = true);

    // 类别名 → class_id
    QMap<QString, qint64> classNameMap();

    // 更新仅接受白名单字段。
    void updateDefectClass(qint64 classId, const QVariantMap& fields);


    QVector<QVariantMap> listModels();
    // 空 map 表示还没设置当前模型
    QVariantMap activeModel();

    // 登记一个模型
    qint64 registerModel(const QString& modelName, const QString& version,
                         const QString& onnxPath, const QStringList& classNames,
                         const QString& backbone = QString(),
                         double confDefault = 0.25, double iouDefault = 0.45,
                         double scoreThresh = 0.001, int detectionsPerImage = 100,
                         std::optional<double> mAP = {}, bool isActive = false,
                         const QString& remark = QString());

    void setActiveModel(qint64 modelId);
    void updateModel(qint64 modelId, const QVariantMap& fields);
    void deleteModel(qint64 modelId);


    QVector<QVariantMap> listStandards();

    // 按 standard_no upsert，返回 id
    qint64 upsertStandard(const QVariantMap& fields);

    QVector<QVariantMap> listSettings(bool onlyActive = true);

    // fields 里带 "id" 就是改，不带就是新增
    qint64 saveSettings(const QVariantMap& fields);

    void deleteSettings(qint64 settingsId);

    // 读某份评定设置下的判据（行数据，UI 直接用）
    QVector<QVariantMap> listRules(qint64 settingsId);

    // fields 里带 "id" 就是改判据，不带就是新增
    qint64 saveRule(const QVariantMap& fields);

    void deleteRule(qint64 ruleId);


    // image_no 自动生成（IMG + 时间戳），调用方不用管
    qint64 createImage(const NewImage& params);

    // 空 map 表示没有这条记录
    QVariantMap getImage(qint64 imageId);

    // 更新仅接受白名单字段。
    void updateImage(qint64 imageId, const QVariantMap& fields);

    QVector<QVariantMap> listImages(const QString& status = QString(),
                                    const QString& keyword = QString(),
                                    bool includeDeleted = false, int limit = 200,
                                    int offset = 0);

    int countImages(const QString& status = QString(), const QString& keyword = QString(),
                    bool includeDeleted = false);

    // 软删影像，并把名下所有有效缺陷一起标成已删除
    void softDeleteImage(qint64 imageId);

    void restoreImage(qint64 imageId);

    // 库里存的是相对路径，这里拼成绝对路径
    QString imageAbsPath(const QVariantMap& image, bool preview = false);


    // 用一次推理的结果整体替换该影像的 AI 缺陷，返回写入条数
    int replaceAiDefects(qint64 imageId, const QVector<Detection>& detections,
                         std::optional<qint64> modelId, const QString& modelVersion,
                         double confThreshold, double inferenceMs);

    // 人工补录一个漏检，返回 result_id
    qint64 addManualDefect(qint64 imageId, const QString& className, const DefectBox& box,
                           std::optional<double> confidence = {},
                           std::optional<int> severityLevel = {},
                           std::optional<bool> isOverLimit = {},
                           const QString& comment = QString(),
                           const QString& operatorName = QString(),
                           const QString& source = QString());

    // 复核修改：改类别 / 改等级 / 改超标 / 改框
    void modifyDefect(qint64 defectId, const QString& className = QString(),
                      std::optional<int> severityLevel = {},
                      std::optional<bool> isOverLimit = {},
                      std::optional<DefectBox> box = {},
                      const QString& reason = QString(),
                      const QString& operatorName = QString(),
                      bool clearSeverityLevel = false,
                      bool clearOverLimit = false,
                      const QString& source = QString());

    void deleteDefect(qint64 defectId, const QString& reason = QString(),
                      const QString& operatorName = QString());

    // 恢复一个被软删的缺陷
    void restoreDefect(qint64 defectId, const QString& reason = QString(),
                       const QString& operatorName = QString());


    QVector<QVariantMap> listDefects(qint64 imageId, bool includeDeleted = false);

    // 空 map 表示没有这条记录
    QVariantMap getDefect(qint64 defectId);

    // 重算并回写 image_record.defect_count（只数 ACTIVE），返回计数
    int refreshDefectCount(qint64 imageId);

    // 把规则判定结果回写到缺陷表
    void applyJudgements(qint64 imageId, const std::map<qint64, Judgement>& judgements);

    // 对整张影像跑一遍规则
    JudgementResult judgeImage(qint64 imageId);


    QVector<QVariantMap> listChangelog(qint64 defectId);
    QVector<QVariantMap> listImageChangelog(qint64 imageId);


    QVector<QVariantMap> listRegions(qint64 imageId);

    qint64 saveRegion(qint64 imageId, const QString& regionType, const DefectBox& box,
                      std::optional<double> iqiSpacingMm = {},
                      std::optional<int> iqiPixels = {});

    void deleteRegion(qint64 regionId);

    // 由「像质计」区域反算 pixel_size_mm = 间距 / 像素数
    double calibrateFromIqi(qint64 imageId);

    QVector<QVariantMap> listMeasurements(qint64 imageId);

    // 存一条测量
    qint64 saveMeasurement(qint64 imageId, const QString& measureType, const DefectBox& box,
                           const QString& remark = QString());

    void deleteMeasurement(qint64 measureId);


    // 把原图复制进 data/images/，返回（相对路径, 字节数）
    StoredFile storeOriginal(const QString& source);

    // 存展示图到 data/previews/，返回相对路径
    QString storePreview(qint64 imageId, const QImage& image, int quality = 92);


    // 补一条变更日志（对应 Python 的 _append_log）
    void appendLog(qint64 defectId, qint64 imageId, const QString& changeType,
                   const QVariantMap& before, const QVariantMap& after,
                   const QString& reason = QString(),
                   const QString& operatorName = QString());

    // SQL 失败即抛（带 lastError 与语句），避免错误被静默吞掉
    void executeOrThrow(const QString& sql, const QVariantList& params = {});

    // 同上，插入并返回 rowid
    qint64 insertOrThrow(const QString& sql, const QVariantList& params = {});

private:
    // listImages / countImages 共用的 WHERE 拼装
    QString buildImageFilter(const QString& status, const QString& keyword,
                             bool includeDeleted, QVariantList& params) const;

    // listRules 的强类型版本，给 judgeImage 用
    std::vector<Rule> loadRuleStructs(qint64 settingsId);

    Database& db_;
    QString dataDir_;
    QString imagesDir_;
    QString previewsDir_;
};

// IMG 编号用的紧凑时间戳（yyyyMMddHHmmss + 2 位百分秒，共 16 位）
QString datetimeNowCompact();

}