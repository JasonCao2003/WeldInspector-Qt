#pragma once

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <memory>

class QFile;
class QTextStream;

namespace weld {

inline constexpr int kLogBackupDays = 14;
inline constexpr int kLogMaxEntries = 200;
inline constexpr const char* kDateFormat = "yyyy-MM-dd HH:mm:ss";
inline constexpr const char* kRotateSuffix = "yyyy-MM-dd";

inline constexpr const char* kAppLogName = "app.log";
inline constexpr const char* kDetectLogName = "detect.log";
inline constexpr const char* kErrorLogName = "error.log";

inline constexpr const char* kDetectTag = "DETECT";

struct Category {
    QString key;
    QString fileName;
    QString label;
};
QVector<Category> logCategories();

// 级别 -> 中文名 + 表格颜色
QString levelLabel(const QString& level);
QString levelColor(const QString& level);

struct LogEntry {
    QString time;
    QString level;
    QString source;
    QString message;
    QString path;
};

struct LogFileInfo {
    QString path;
    QString category;
    bool archived = false;
    qint64 size = 0;
    QString modified;
};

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

class Logger {
public:
    static Logger& instance();

    // 配置全局日志
    void setup(const QString& logDir, const QString& level = QStringLiteral("INFO"),
               bool console = true, int backupDays = kLogBackupDays);

    QString dir() const { return dir_; }

    // 按类别写一条
    void write(const QString& category, const QString& level, const QString& loggerName,
               const QString& message);

    void app(const QString& level, const QString& loggerName, const QString& message);
    void detect(const QString& message);
    void error(const QString& loggerName, const QString& message);

    // 每图一条检测摘要
    QString logDetection(const DetectionLogFields& fields);

    void logBatchStart(int total, double confThreshold, const QString& model,
                       const QString& device);
    void logBatchDone(int ok, int failed, int defects, double elapsedMs, bool canceled);

    // 启动信息（环境、推理后端）
    void logStartupInfo(const QString& appName, const QString& version,
                        const QString& dataDir);

    void flushAll();

private:
    Logger() = default;
    struct Sink;

    void writeTo(Sink& sink, const QString& level, const QString& loggerName,
                 const QString& message);
    void rotateIfNeeded(Sink& sink);
    // 把 sink 的文件裁到只剩最新 kLogMaxEntries 条记录
    void trimToMaxEntries(Sink& sink);
    // 打开（或惰性重建）一个 sink 的文件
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

#define WELD_LOG(level, name, message) \
    ::weld::Logger::instance().app(level, name, QStringLiteral(message))

// 单调时钟毫秒（给「本张图耗时」用，不受改系统时间影响）
double nowMs();

// 列出日志目录下的所有日志文件，按「新 → 旧」排序
QVector<LogFileInfo> listLogFiles(const QString& logDir);

// 读若干日志文件，按时间倒序返回最后 limit 条
QVector<LogEntry> readEntries(const QStringList& paths, int limit = 500,
                              const QStringList& levels = {}, const QString& keyword = {});

// 取文件最后 lines 行（正序）
QStringList readTail(const QString& path, int lines = 200);

// 清空日志（当前文件与所有轮转备份），返回清掉的文件数
int clearLogs(const QString& logDir);

// [Detection, ...] -> {"crack": 2, ...} 的计数辅助
QMap<QString, int> classCounts(const QStringList& classNames);

// 未捕获异常写进 error.log（含栈信息）
void installCrashHandlers();

}