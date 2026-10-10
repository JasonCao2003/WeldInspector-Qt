// 三路日志 + 供界面读取的解析器 —— 对应 Python 版 weldinspector/logs.py。
//
// ==========  ===========================================  ================
// 文件          内容                                        收哪些记录
// ==========  ===========================================  ================
// app.log       应用运行日志：启动、加载模型、导入导出…      INFO 起
// detect.log    检测日志：每张图一条摘要                    只收检测 logger
// error.log     错误日志：所有 ERROR/CRITICAL + 栈信息      全局
// ==========  ===========================================  ================
//
// ⚠️ 行格式必须与 Python 版逐字一致（旧日志要能被本程序解析，
//    本程序写的日志也要能被旧工具解析）：
//      2026-09-30 17:05:12 [DETECT] result=OK image_id=12 ...
//      2026-09-30 17:05:12 [INFO] weldinspector.ui: 模型已加载
#pragma once

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <memory>

class QFile;
class QTextStream;

namespace weld {

/// 按天切分，保留天数（含当天）。
inline constexpr int kLogBackupDays = 14;
/// 每个日志文件最多保留的**记录条数**（最新的 N 条，超出即从头裁掉）。
///
/// ⚠️ 计数单位是「记录」而不是「行」：error.log 的 traceback 是续行
///    （不带时间戳头），它跟着所属记录一起保留 / 一起裁掉。
inline constexpr int kLogMaxEntries = 200;
inline constexpr const char* kDateFormat = "yyyy-MM-dd HH:mm:ss";
/// 轮转后的文件名后缀（app.log.2026-09-29）。
inline constexpr const char* kRotateSuffix = "yyyy-MM-dd";

inline constexpr const char* kAppLogName = "app.log";
inline constexpr const char* kDetectLogName = "detect.log";
inline constexpr const char* kErrorLogName = "error.log";

/// 检测摘要专用 logger：只落 detect.log，不灌 app.log。
inline constexpr const char* kDetectTag = "DETECT";

/// 日志类别 -> (文件名, 中文名)。UI 下拉框直接用它。
struct Category {
    QString key;
    QString fileName;
    QString label;
};
QVector<Category> logCategories();

/// 级别 -> 中文名 + 表格颜色。
QString levelLabel(const QString& level);
QString levelColor(const QString& level);

/// 一条日志记录。
struct LogEntry {
    QString time;
    QString level;
    QString source;
    QString message;
    QString path;
};

/// 日志文件列表里的一项。
struct LogFileInfo {
    QString path;
    QString category;
    bool archived = false;
    qint64 size = 0;
    QString modified;
};

/// 单条检测摘要（写 detect.log 的那一行）。
struct DetectionLogFields {
    int imageId = -1;
    QString fileName;
    QString fileFormat;
    int width = 0;
    int height = 0;
    double confThreshold = -1.0;
    QString model;
    QString device;
    double inferenceMs = -1.0;
    double totalMs = -1.0;
    int detections = 0;
    QMap<QString, int> counts;
    QString operatorName;
    QString result = QStringLiteral("OK");
    QString error;
};

/// 全局日志设施。幂等：重复 setup 会先摘掉上次装的 handler。
class Logger {
public:
    static Logger& instance();

    /// 配置全局日志。任何其他初始化之前、越早越好调用。
    void setup(const QString& logDir, const QString& level = QStringLiteral("INFO"),
               bool console = true, int backupDays = kLogBackupDays);

    QString dir() const { return dir_; }

    /// 按类别写一条。
    void write(const QString& category, const QString& level, const QString& loggerName,
               const QString& message);

    void app(const QString& level, const QString& loggerName, const QString& message);
    void detect(const QString& message);
    void error(const QString& loggerName, const QString& message);

    /// 每图一条检测摘要。result != OK 时额外投一条到 error.log。
    QString logDetection(const DetectionLogFields& fields);

    void logBatchStart(int total, double confThreshold, const QString& model,
                       const QString& device);
    void logBatchDone(int ok, int failed, int defects, double elapsedMs, bool canceled);

    /// 启动信息（环境、推理后端）。
    void logStartupInfo(const QString& appName, const QString& version,
                        const QString& dataDir);

    void flushAll();

private:
    Logger() = default;
    struct Sink;

    void writeTo(Sink& sink, const QString& level, const QString& loggerName,
                 const QString& message);
    void rotateIfNeeded(Sink& sink);
    /// 把 sink 的文件裁到只剩最新 kLogMaxEntries 条记录。
    void trimToMaxEntries(Sink& sink);
    /// 打开（或惰性重建）一个 sink 的文件。
    static void openSink(Sink* sink);

    QString dir_;
    QString level_ = QStringLiteral("INFO");
    int backupDays_ = kLogBackupDays;
    std::unique_ptr<Sink> app_;
    std::unique_ptr<Sink> detect_;
    std::unique_ptr<Sink> error_;
    std::unique_ptr<QTextStream> console_;
    QDate currentDate_;
    bool rotating_ = false;
};

/// 便捷宏：在作用域里打一条应用日志。
#define WELD_LOG(level, name, message) \
    ::weld::Logger::instance().app(level, name, QStringLiteral(message))

/// 单调时钟毫秒（给「本张图耗时」用，不受改系统时间影响）。
double nowMs();

/// 列出日志目录下的所有日志文件，按「新 → 旧」排序。
QVector<LogFileInfo> listLogFiles(const QString& logDir);

/// 读若干日志文件，按时间倒序返回最后 limit 条。
///
/// 倒着读是为了「读到 limit 就停」：近期日志才是用户想看的。
/// traceback 是续行（不带时间戳头），在倒序里出现在所属记录之前，
/// 所以先攒再贴回去，还原成「记录头在前、续行在后」。
QVector<LogEntry> readEntries(const QStringList& paths, int limit = 500,
                              const QStringList& levels = {}, const QString& keyword = {});

/// 取文件最后 lines 行（正序）。
QStringList readTail(const QString& path, int lines = 200);

/// 清空日志（当前文件与所有轮转备份），返回清掉的文件数。
///
/// ⚠️ 用**截断**而不是删除：正在被持有的文件句柄如果被 unlink，
/// 之后写入会进到已删除的 inode，日志就「凭空消失」了。
int clearLogs(const QString& logDir);

/// ``[Detection, ...] -> {"crack": 2, ...}`` 的计数辅助。
QMap<QString, int> classCounts(const QStringList& classNames);

/// 未捕获异常写进 error.log（含栈信息）。
void installCrashHandlers();

}  // namespace weld