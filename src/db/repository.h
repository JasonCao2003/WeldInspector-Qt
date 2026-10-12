// 焊缝评片业务数据访问层 —— 对应 Python 版 weldinspector/db/repository.py。
//
// SQL 全部收在这一层：UI 只调方法，不直接写 SQL。所有方法共用同一个
// Database 实例（database.h 内部有递归锁，UI 主线程与推理线程可并发调用）。
//
// ⚠️ 三条不能违反的约定（改这份文件前先读完）：
//
//   1. **NULL ≠ 空串**。行数据一律是 QVariantMap，SQL NULL 落成 **invalid**
//      的 QVariant（见 database.cpp 的 readRow）。`severity_level` /
//      `is_over_limit` / `pixel_size_mm` 都是三态字段，一旦把 NULL 当 0，
//      「未定级」会被显示成「0 级 / 合格」。取值统一走
//      optDouble / optInt / optBool / optId，写回统一走 *OrNull。
//   2. **None ≠ 0**。Python 里凡是 `X | None` 的，C++ 一律用 std::optional，
//      **不允许拿 0 顶替** —— core/rules.cpp 的 computeMetrics 同此约定：
//      未标定时 mm 值必须留空。
//   3. **defect_change_log 只追加**。schema.sql 里有阻断 UPDATE/DELETE 的
//      触发器，本文件任何地方都只往这张表 INSERT，**绝不 UPDATE/DELETE**。
//
// 另外：多语句写入一律放进 db.transaction()，否则中途失败会留下半套数据
// （典型：重新检测时旧缺陷已标删、新缺陷没插进去）。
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

// -- 影像状态 ---------------------------------------------------------------
inline constexpr const char* STATUS_PENDING = "pending";
inline constexpr const char* STATUS_DETECTING = "detecting";
inline constexpr const char* STATUS_COMPLETED = "completed";
inline constexpr const char* STATUS_FAILED = "failed";
inline constexpr const char* STATUS_REVIEWED = "reviewed";

/// listImages / countImages 的 status 过滤值：一次查「已完成 + 已复核」。
/// 不是数据库里的状态字面量，只是查询参数里的一个快捷说法。
inline constexpr const char* STATUS_FINISHED_ALIAS = "finished";

/// 「已完成」与「已复核」都算检测流程结束。
inline constexpr const char* FINISHED_STATUSES[] = {STATUS_COMPLETED, STATUS_REVIEWED};

// -- 缺陷来源 / 状态 --------------------------------------------------------
inline constexpr const char* SOURCE_AI = "AI";
inline constexpr const char* SOURCE_MANUAL = "MANUAL";
/// 复核员在人工复核里改过位置（AI 检出 → 人工校正）。改类别 / 等级**不算**。
inline constexpr const char* SOURCE_REVIEW = "REVIEW";

inline constexpr const char* DEFECT_ACTIVE = "ACTIVE";
inline constexpr const char* DEFECT_DELETED = "DELETED";

/// createImage 的 source_type 缺省值（不是数据库默认值，库里没这层）。
/// ⚠️ 默认来源。**中文常量必须用 QStringLiteral**，
///    早先这里是 `SOURCE_TYPE_DEFAULT` —— 源文件是 UTF-8，
///    fromLatin1 把每个字节当 Latin-1 码点，写进库的 source_type 是乱码，
///    而且编译与运行都不报错。
inline const QString SOURCE_TYPE_DEFAULT = QStringLiteral("人工上传");

// -- 变更类型 ---------------------------------------------------------------
inline constexpr const char* CHANGE_ADD = "ADD";
inline constexpr const char* CHANGE_DELETE = "DELETE";
inline constexpr const char* CHANGE_RESTORE = "RESTORE";
inline constexpr const char* CHANGE_CLASS = "CLASS";
inline constexpr const char* CHANGE_LEVEL = "LEVEL";
inline constexpr const char* CHANGE_BOUND = "BOUND";
inline constexpr const char* CHANGE_NOTE = "NOTE";
inline constexpr const char* CHANGE_SOURCE = "SOURCE";

/// defect_result.action_type 里「人工改过」那一档（与 CHANGE_* 分属两张表语义，
/// 不是 change_type，别混用）。
inline constexpr const char* ACTION_MODIFY = "MODIFY";

// -- 区域类型 ---------------------------------------------------------------
inline constexpr const char* REGION_WELD = "WELD";
inline constexpr const char* REGION_ROI = "ROI";
inline constexpr const char* REGION_IQI = "IQI";

// -- 数据目录下的两个子目录（库里只记相对路径）------------------------------
inline constexpr const char* SUBDIR_IMAGES = "images";
inline constexpr const char* SUBDIR_PREVIEWS = "previews";

/// 展示图体积上限（字节）。
///
/// ⚠️ **这里从 2MB 提到 6MB，是一次有代价的取舍，请读下面这段。**
///
///    旧值 2MB 配 q50 的下限，对 4096×4096 的射线片意味着：
///    JPEG 存不下 → 一路降到 q50 → 焊缝附近 1~2px 的小气孔出现明显块效应。
///    而这个软件的核心卖点之一就是「定量：孔径 1.2mm」—— 在块效应上量尺寸，
///    量出来的数没有意义。
///
///    代价：单张预览从 ≤2MB 涨到 ≤6MB，一千张片子多占 ~4GB 磁盘。
///    换来的：人工复核首屏占位图基本无可见压缩痕迹，且 16bit 原图解码完成后
///    立即替换，**所有定量与黑度计算都只用原图**，预览图永远不参与测量。
inline constexpr int PREVIEW_MAX_BYTES = 6 * 1024 * 1024;
/// 展示图 JPEG 质量的最低档（降质循环的终点）。
///
/// ⚠️ 从 50 提到 70。q50 在灰度平坦区（射线片的大片本底）会出现
///    「值抖动」，评片时看起来像噪点——而噪点会直接干扰缺陷判读。
///    配合灰度 JPEG（同质量下体积约 1/3），q70 实际比旧的 RGB q50 更省。
inline constexpr int PREVIEW_MIN_QUALITY = 70;
/// 降质循环的步长。
inline constexpr int PREVIEW_QUALITY_STEP = 5;

/// 表驱动的一对「内部值 / 中文名」。UI 下拉框与筛选器都遍历这个数组，
/// 不另写一份 if-else（少一处漏改的可能）。
struct LabelEntry {
    const char* key;
    const char* label;
};

/// 对应 Python 的 STATUS_LABELS / CHANGE_LABELS / REGION_LABELS。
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

/// 未知值原样返回（前端会显示原始串，便于发现脏数据）。
QString statusLabel(const QString& status);
QString changeLabel(const QString& changeType);
QString regionLabel(const QString& regionType);

/// 缺陷来源显示名：AI / 人工 / 复核。认不出的原样返回。
///
/// ⚠️ 存储值永远是**稳定代码**（AI / MANUAL / REVIEW），显示名只用于界面。
QString sourceLabel(const QString& source);

// -- 推理结果 ---------------------------------------------------------------

// ⚠️ Detection 只在 core/infer.h 定义一次。这里直接复用，不要再抄一份 ——
//    两个同名不同定义的类型会在 include 顺序不同的地方炸掉。

/// 轴对齐矩形。Python 里是一串裸坐标参数，C++ 里收成一个结构体，
/// 免得 (xMin, yMin) 和 (xMax, yMax) 传反。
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

/// createImage 的入参（18 个可选字段，用结构体比 18 个默认参数安全得多）。
struct NewImage {
    QString fileName;
    QString filePath;        ///< 相对 data/ 的路径，如 images/xxx.dcm
    QString fileFormat;
    std::optional<qint64> fileSize;
    std::optional<int> width;
    std::optional<int> height;
    QString imageType;
    QString sourceType = SOURCE_TYPE_DEFAULT;
    /// 空 map ⇒ metadata 列写 NULL（Python：空 dict 也当没有）。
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

/// store_original 的产物：相对路径 + 字节数。
struct StoredFile {
    QString relativePath;    ///< 如 images/9f2c....dcm
    qint64 size = 0;
};

/// judge_image 的产物。缺陷上的 mm 尺寸 / severity_level / is_over_limit
/// 已在**内存里**就地更新（与 Python 一致，不落库；要落库走 applyJudgements）。
struct JudgementResult {
    QVector<QVariantMap> defects;
    QString grade;           ///< 建议质量等级（不是最终结论）
};

/// 焊缝评片的数据操作集合。
class Repository {
public:
    /// 会顺带创建 data/images 与 data/previews（幂等）。
    Repository(Database& db, const QString& dataDir);

    Repository(const Repository&) = delete;
    Repository& operator=(const Repository&) = delete;

    Database& db() { return db_; }
    const QString& dataDir() const { return dataDir_; }
    QString imagesDir() const { return imagesDir_; }
    QString previewsDir() const { return previewsDir_; }

    // -- 缺陷类别 ---------------------------------------------------------

    /// 把模型的 classNames 同步进 defect_class。
    ///
    /// name 必须与权重 CLASS_NAMES **逐字一致** —— 推理结果就是靠名字反查
    /// class_id 的。已有类别只更新 model_label，不覆盖人工填的
    /// code / shape_type / severity_default。
    void syncDefectClasses(const QStringList& classNames, bool replace = false);

    QVector<QVariantMap> listDefectClasses(bool onlyEnabled = true);

    /// 类别名 → class_id。推理结果反查用。
    QMap<QString, qint64> classNameMap();

    /// 只接受白名单字段（见 .cpp），其余静默忽略 —— 与 Python 的
    /// `**fields` 过滤语义一致（对话框会多传键，不能因此报错）。
    void updateDefectClass(qint64 classId, const QVariantMap& fields);

    // -- 模型 -------------------------------------------------------------

    QVector<QVariantMap> listModels();
    /// 空 map 表示还没设置当前模型。
    QVariantMap activeModel();

    /// 登记一个模型。同一 (modelName, version) 会更新而不是插重复行，
    /// 返回 model_id。
    ///
    /// mAP 可空（没测过精度就留 NULL，别写 0 —— 0 会被当成「精度为零」）。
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

    // -- 行业标准 / 评定设置 ----------------------------------------------

    QVector<QVariantMap> listStandards();

    /// 按 standard_no upsert，返回 id。standard_no 为空抛 std::runtime_error。
    qint64 upsertStandard(const QVariantMap& fields);

    QVector<QVariantMap> listSettings(bool onlyActive = true);

    /// fields 里带 "id" 就是改，不带就是新增。返回最终 id。
    qint64 saveSettings(const QVariantMap& fields);

    void deleteSettings(qint64 settingsId);

    /// 读某份评定设置下的判据（行数据，UI 直接用）。
    QVector<QVariantMap> listRules(qint64 settingsId);

    /// fields 里带 "id" 就是改判据，不带就是新增。返回 rule_id。
    qint64 saveRule(const QVariantMap& fields);

    void deleteRule(qint64 ruleId);

    // -- 影像 -------------------------------------------------------------

    /// image_no 自动生成（IMG + 时间戳），调用方不用管。
    qint64 createImage(const NewImage& params);

    /// 空 map 表示没有这条记录。
    QVariantMap getImage(qint64 imageId);

    /// 只接受白名单字段；metadata 传 map / list 会自动转 JSON 文本。
    void updateImage(qint64 imageId, const QVariantMap& fields);

    QVector<QVariantMap> listImages(const QString& status = QString(),
                                    const QString& keyword = QString(),
                                    bool includeDeleted = false, int limit = 200,
                                    int offset = 0);

    int countImages(const QString& status = QString(), const QString& keyword = QString(),
                    bool includeDeleted = false);

    /// 软删影像，并把名下所有有效缺陷一起标成已删除。
    void softDeleteImage(qint64 imageId);

    void restoreImage(qint64 imageId);

    /// 库里存的是相对路径，这里拼成绝对路径。
    /// preview=true 时优先用 preview_path，回退到 file_path。
    QString imageAbsPath(const QVariantMap& image, bool preview = false);

    // -- 缺陷 -------------------------------------------------------------

    /// 用一次推理的结果**整体替换**该影像的 AI 缺陷，返回写入条数。
    ///
    /// 先把旧的 ACTIVE AI 缺陷标删（MANUAL 人工补录的保留），再插新的 ——
    /// 同一张图反复检测靠这个保证不重复累加。
    ///
    /// 写入后按影像所属评定配置的判据（设置 → 标准 → 评判依据）**自动判定并
    /// 入库**：
    ///  * 刚写入的每条 AI 缺陷填 severity_level / is_over_limit；
    ///  * 整图填 quality_grade（按全部有效缺陷汇总）。
    /// 没有配置或规则未命中时缺陷级别留 NULL（未定级）。缺陷只动本次插入的行。
    int replaceAiDefects(qint64 imageId, const QVector<Detection>& detections,
                         std::optional<qint64> modelId, const QString& modelVersion,
                         double confThreshold, double inferenceMs);

    /// 人工补录一个漏检，返回 result_id。
    /// @param source 来源；空串按 MANUAL。复核对话框可显式指定（AI / MANUAL / REVIEW）。
    qint64 addManualDefect(qint64 imageId, const QString& className, const DefectBox& box,
                           std::optional<double> confidence = {},
                           std::optional<int> severityLevel = {},
                           std::optional<bool> isOverLimit = {},
                           const QString& comment = QString(),
                           const QString& operatorName = QString(),
                           const QString& source = QString());

    /// 复核修改：改类别 / 改等级 / 改超标 / 改框。
    ///
    /// **会按变更的方面记多条日志**：优先级 CLASS > LEVEL > BOUND > NOTE，
    /// 且 severity 与 is_over_limit 都变时记两条 LEVEL（与 Python 版逐条对应）。
    /// Python 的 docstring 提到服务端 ReviewService.modify 的 LEVEL 分支少了
    /// `not CLASS` 判断，会把「同时改类别和等级」记成 CLASS 而丢掉等级变更；
    /// 这里如实记全，before/after JSON 也带全部差异。
    ///
    /// defectId 不存在 ⇒ 抛 std::runtime_error。
    ///
    /// @param clearSeverityLevel  把 severity_level 写成 **NULL**（未定级）。
    ///        与 severityLevel 分开是因为 `std::optional<int>{nullopt}` 已经
    ///        占用了「不改这个字段」的含义 —— 没有第二个三态就没法表达
    ///        「明确清空」。撤销栈需要这个：把等级从「未定级」改成 2 之后
    ///        撤销，必须能改回 NULL，否则库里会永久留下一个凭空的 2 级。
    /// @param clearOverLimit  同上，把 is_over_limit 写成 **NULL**（未定级）。
    /// @param source  显式改来源（AI / MANUAL / REVIEW）。**空串 = 不改**；
    ///        给了值时「改框自动标 REVIEW」不再覆盖它（显式优先）。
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

    /// 恢复一个被软删的缺陷。未被删时抛 std::runtime_error。
    void restoreDefect(qint64 defectId, const QString& reason = QString(),
                       const QString& operatorName = QString());


    QVector<QVariantMap> listDefects(qint64 imageId, bool includeDeleted = false);

    /// 空 map 表示没有这条记录。
    QVariantMap getDefect(qint64 defectId);

    /// 重算并回写 image_record.defect_count（只数 ACTIVE），返回计数。
    int refreshDefectCount(qint64 imageId);

    /// 把规则判定结果回写到缺陷表。
    ///
    /// imageId 只是为了和 Python 签名对齐（调用方本来就按影像组织判定结果），
    /// 真正定位靠 key（result_id）。
    void applyJudgements(qint64 imageId, const std::map<qint64, Judgement>& judgements);

    /// 对整张影像跑一遍规则。影像不存在 ⇒ 抛 std::runtime_error。
    ///
    /// 缺陷上的 severity_level / is_over_limit / mm 尺寸只在返回的内存
    /// QVariantMap 上更新，**不落库** —— 最终等级要评片人点选确认。
    /// 要落库走 applyJudgements。
    JudgementResult judgeImage(qint64 imageId);

    // -- 变更历史 ---------------------------------------------------------

    QVector<QVariantMap> listChangelog(qint64 defectId);
    QVector<QVariantMap> listImageChangelog(qint64 imageId);

    // -- 区域 / 测量 -------------------------------------------------------

    QVector<QVariantMap> listRegions(qint64 imageId);

    qint64 saveRegion(qint64 imageId, const QString& regionType, const DefectBox& box,
                      std::optional<double> iqiSpacingMm = {},
                      std::optional<int> iqiPixels = {});

    void deleteRegion(qint64 regionId);

    /// 由「像质计」区域反算 pixel_size_mm = 间距 / 像素数。
    /// 没有填全间距与像素数的区域 ⇒ 抛 std::runtime_error。
    double calibrateFromIqi(qint64 imageId);

    QVector<QVariantMap> listMeasurements(qint64 imageId);

    /// 存一条测量。real_length_mm / real_area_mm2 按**有效**像素间距算
    /// （DICOM 标签 > 设备缺省 0.0313）。
    qint64 saveMeasurement(qint64 imageId, const QString& measureType, const DefectBox& box,
                           const QString& remark = QString());

    void deleteMeasurement(qint64 measureId);

    // -- 文件搬运 ---------------------------------------------------------

    /// 把原图复制进 data/images/，返回（相对路径, 字节数）。
    /// 目标名是 uuid 十六进制 + 原后缀小写；复制失败抛 std::runtime_error。
    StoredFile storeOriginal(const QString& source);

    /// 存展示图到 data/previews/，返回相对路径。
    ///
    /// 降质循环：quality 每档 -PREVIEW_QUALITY_STEP 直到 PREVIEW_MIN_QUALITY，
    /// 或体积降到 PREVIEW_MAX_BYTES 以内就停。
    ///
    /// ⚠️ **灰度图按灰度 JPEG 存**，不转 RGB。射线片本来就是灰度的，
    ///    存成 3 通道等于把同样的质量预算摊到三份数据上 —— q70 的灰度
    ///    JPEG 体积 ≈ q50 的 RGB JPEG，而画质好得多。
    ///
    /// ⚠️ **不缩放**。预览图必须与原图**像素尺寸一致** —— 人工复核先用预览
    ///    占位显示（叠加框按原始坐标画在它上面），尺寸一差框就整体错位。
    QString storePreview(qint64 imageId, const QImage& image, int quality = 92);

    // -- 低层入口（公开给同包内需要绕过白名单的模块）------------------------

    /// 补一条变更日志（对应 Python 的 _append_log）。
    ///
    /// before / after 为空 map 时写 NULL（与 Python 的 `if before else None`
    /// 一致）。**只 INSERT，永不对 defect_change_log 发 UPDATE / DELETE** ——
    /// schema.sql 里的触发器会直接 ABORT。
    ///
    /// 日常业务请走 replaceAiDefects / addManualDefect / modifyDefect /
    /// deleteDefect / restoreDefect，它们已经各自记好日志；这个入口是给
    /// 「导入 labelme 标注」这类需要手工补审计的场合。
    void appendLog(qint64 defectId, qint64 imageId, const QString& changeType,
                   const QVariantMap& before, const QVariantMap& after,
                   const QString& reason = QString(),
                   const QString& operatorName = QString());

    /// SQL 失败即抛（带 lastError 与语句），避免错误被静默吞掉。
    void executeOrThrow(const QString& sql, const QVariantList& params = {});

    /// 同上，插入并返回 rowid。
    qint64 insertOrThrow(const QString& sql, const QVariantList& params = {});

private:
    /// listImages / countImages 共用的 WHERE 拼装。
    QString buildImageFilter(const QString& status, const QString& keyword,
                             bool includeDeleted, QVariantList& params) const;

    /// listRules 的强类型版本，给 judgeImage 用。
    std::vector<Rule> loadRuleStructs(qint64 settingsId);

    Database& db_;
    QString dataDir_;
    QString imagesDir_;
    QString previewsDir_;
};

/// IMG 编号用的紧凑时间戳（yyyyMMddHHmmss + 2 位百分秒，共 16 位）。
QString datetimeNowCompact();

}  // namespace weld