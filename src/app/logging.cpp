#include "app/logging.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>
#include <QSysInfo>
#include <QTextStream>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <exception>

#include "app/config.h"

namespace weld {
namespace {

QMutex g_mutex;

/// 单个日志文件 + 其轮转状态。
struct SinkImpl {
    QString basePath;
    QString level;
    QFile file;
    QTextStream stream;
    bool open = false;
    QDate date;
    /// 当前文件里的记录条数（含打开时从磁盘数出的存量）。
    int entries = 0;
};

/// 记录头：`2026-09-30 17:05:12 [INFO] ...`。续行（traceback）不带它。
bool isRecordHead(const QString& line) {
    static const QRegularExpression re(
        QStringLiteral("^\\d{4}-\\d{2}-\\d{2} \\d{2}:\\d{2}:\\d{2} \\[[A-Z]+\\]"));
    return re.match(line.trimmed()).hasMatch();
}

/// 数一个日志文件里的记录条数（去尾空行后逐行判记录头）。
int countEntriesInFile(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return 0;
    QTextStream stream(&file);
    const QStringList lines = stream.readAll().split(QLatin1Char('\n'));
    file.close();
    int count = 0;
    for (const QString& line : lines) {
        if (isRecordHead(line)) ++count;
    }
    return count;
}

int levelValue(const QString& level) {
    const QString name = level.toUpper();
    if (name == QStringLiteral("DEBUG")) return 10;
    if (name == QStringLiteral("INFO")) return 20;
    if (name == QStringLiteral("WARNING")) return 30;
    if (name == QStringLiteral("ERROR")) return 40;
    if (name == QStringLiteral("CRITICAL")) return 50;
    return 20;
}

/// 把字段值渲染成日志里的样子：空值给 ``-``，浮点去掉无意义的尾零。
QString fmtField(const QVariant& value) {
    if (!value.isValid() || value.isNull()) return QStringLiteral("-");
    const QString text = value.toString();
    if (text.isEmpty()) return QStringLiteral("-");
    return QString(text).replace(QLatin1Char('\n'), QLatin1Char(' '));
}

}  // namespace

/// Sink 定义放在 .cpp 里，避免头文件暴露 FILE* 等实现细节。
struct Logger::Sink {
    SinkImpl impl;
};

Logger& Logger::instance() {
    static Logger logger;
    return logger;
}

QVector<Category> logCategories() {
    return {
        {QStringLiteral("detect"), QString::fromLatin1(kDetectLogName), QStringLiteral("检测日志")},
        {QStringLiteral("error"), QString::fromLatin1(kErrorLogName), QStringLiteral("错误日志")},
        {QStringLiteral("app"), QString::fromLatin1(kAppLogName), QStringLiteral("应用日志")},
    };
}

QString levelLabel(const QString& level) {
    const QString name = level.toUpper();
    if (name == QStringLiteral("DEBUG")) return QStringLiteral("调试");
    if (name == QStringLiteral("INFO")) return QStringLiteral("信息");
    if (name == QStringLiteral("WARNING")) return QStringLiteral("警告");
    if (name == QStringLiteral("ERROR")) return QStringLiteral("错误");
    if (name == QStringLiteral("CRITICAL")) return QStringLiteral("致命");
    return name;
}

QString levelColor(const QString& level) {
    const QString name = level.toUpper();
    if (name == QStringLiteral("DEBUG")) return QStringLiteral("#909399");
    if (name == QStringLiteral("INFO")) return QStringLiteral("#606266");
    if (name == QStringLiteral("WARNING")) return QStringLiteral("#e6a23c");
    if (name == QStringLiteral("ERROR")) return QStringLiteral("#f56c6c");
    if (name == QStringLiteral("CRITICAL")) return QStringLiteral("#c45656");
    return QStringLiteral("#606266");
}

void Logger::setup(const QString& logDir, const QString& level, bool console,
                   int backupDays) {
    QMutexLocker locker(&g_mutex);

    QDir().mkpath(logDir);
    dir_ = logDir;
    level_ = level.toUpper();
    backupDays_ = backupDays > 0 ? backupDays : kLogBackupDays;

    app_ = std::make_unique<Sink>();
    app_->impl.basePath = logDir + QStringLiteral("/") + QLatin1String(kAppLogName);
    app_->impl.level = QStringLiteral("DEBUG");  // 过滤交给 logger 级别

    detect_ = std::make_unique<Sink>();
    detect_->impl.basePath = logDir + QStringLiteral("/") + QLatin1String(kDetectLogName);
    detect_->impl.level = QStringLiteral("DEBUG");

    error_ = std::make_unique<Sink>();
    error_->impl.basePath = logDir + QStringLiteral("/") + QLatin1String(kErrorLogName);
    error_->impl.level = QStringLiteral("ERROR");

    if (console)
        console_ = std::make_unique<QTextStream>(stderr);
    else
        console_.reset();

    // ⚠️ 三个分类文件**启动即建**（对应 Python 版的 delay=False）。
    //    惰性建的话，在出现过第一次检测失败之前 detect.log / error.log
    //    根本不存在 —— 排障的人打开日志目录只看到 app.log，会误以为
    //    「没报错 = 文件丢了」。宁可留两个空文件。
    currentDate_ = QDate::currentDate();
    for (Sink* sink : {app_.get(), detect_.get(), error_.get()}) openSink(sink);
}

void Logger::writeTo(Sink& sink, const QString& level, const QString& loggerName,
                     const QString& message) {
    SinkImpl& impl = sink.impl;
    const QString stamp = QDateTime::currentDateTime().toString(QLatin1String(kDateFormat));

    // detect.log 的级别位固定写成 DETECT：进入这个文件的只可能是检测摘要，
    // 解析时按 INFO 处理。
    const QString tag = (sink.impl.basePath.endsWith(QLatin1String(kDetectLogName)))
                            ? QString::fromLatin1(kDetectTag)
                            : level.toUpper();
    const QString line = (loggerName.isEmpty() || tag == QLatin1String(kDetectTag))
                             ? QStringLiteral("%1 [%2] %3").arg(stamp, tag, message)
                             : QStringLiteral("%1 [%2] %3: %4").arg(stamp, tag, loggerName, message);

    if (console_) {
        *console_ << line << Qt::endl;
    }

    if (levelValue(level) < levelValue(impl.level)) return;

    if (!impl.open) {
        openSink(&sink);
    } else {
        rotateIfNeeded(sink);
        // ⚠️ 跨天轮转会把文件关掉改名；不在这里补开，紧随其后的这条
        //    记录会写进一个已关闭的句柄（静默丢失）。
        if (!impl.open) openSink(&sink);
    }

    impl.stream << line << Qt::endl;
    impl.stream.flush();
    ++impl.entries;
    // 超出上限就从头裁掉，只留最新 kLogMaxEntries 条。
    if (impl.entries > kLogMaxEntries) trimToMaxEntries(sink);
}

void Logger::trimToMaxEntries(Sink& sink) {
    SinkImpl& impl = sink.impl;
    if (!impl.open) return;

    impl.stream.flush();
    impl.file.close();
    impl.open = false;

    QFile in(impl.basePath);
    QStringList lines;
    if (in.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream stream(&in);
        lines = stream.readAll().split(QLatin1Char('\n'));
        in.close();
    }
    while (!lines.isEmpty() && lines.last().isEmpty()) lines.removeLast();

    // 记录起点：每条记录从它的记录头开始（续行跟着走）。
    QVector<int> starts;
    for (int i = 0; i < lines.size(); ++i) {
        if (isRecordHead(lines.at(i))) starts.append(i);
    }
    int keepFrom = 0;
    if (starts.size() > kLogMaxEntries) keepFrom = starts.at(starts.size() - kLogMaxEntries);

    // 重写文件：只保留 keepFrom 起的部分（含末条记录的续行）。
    QFile out(impl.basePath);
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        QTextStream stream(&out);
        for (int i = keepFrom; i < lines.size(); ++i) stream << lines.at(i) << '\n';
        stream.flush();
        out.close();
    }

    // 重新以追加方式打开（openSink 会顺带把 records 数重新数准）。
    impl.entries = 0;
    openSink(&sink);
}

void Logger::openSink(Sink* sink) {
    if (sink == nullptr || sink->impl.open) return;
    SinkImpl& impl = sink->impl;
    impl.file.setFileName(impl.basePath);
    if (!impl.file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
    impl.stream.setDevice(&impl.file);
    impl.date = QDate::currentDate();
    impl.open = true;
    // 磁盘上可能已有存量（追加打开还没轮转过）—— 数出来当起始计数，
    // 否则「重启后继续写」永远不会触发裁剪。
    impl.entries = countEntriesInFile(impl.basePath);
}

void Logger::rotateIfNeeded(Sink& sink) {
    SinkImpl& impl = sink.impl;
    const QDate today = QDate::currentDate();
    if (impl.date == today) return;
    if (rotating_) return;

    rotating_ = true;
    impl.stream.flush();
    impl.file.close();
    impl.open = false;

    // 轮转后当前文件改名成 <base>.<日期>（日期是**最后写入**的那天，
    // 与 Python 版 TimedRotatingFileHandler 的 suffix 口径一致）。
    const QString archived = impl.basePath + QLatin1Char('.') +
                             impl.date.toString(QLatin1String(kRotateSuffix));
    QFile::remove(archived);
    QFile::rename(impl.basePath, archived);

    // 保留 backupDays_ 天，更早的删掉。
    QDir dir(QFileInfo(impl.basePath).absolutePath());
    const QString prefix = QFileInfo(impl.basePath).fileName() + QLatin1Char('.');
    QDate cutoff = today.addDays(-backupDays_ + 1);
    const QFileInfoList all = dir.entryInfoList({prefix + "*"}, QDir::Files, QDir::Name);
    for (const QFileInfo& info : all) {
        const QString suffix = info.fileName().mid(prefix.size());
        const QDate stamp = QDate::fromString(suffix, QLatin1String(kRotateSuffix));
        if (stamp.isValid() && stamp < cutoff) QFile::remove(info.absoluteFilePath());
    }

    impl.date = today;
    rotating_ = false;
}

void Logger::app(const QString& level, const QString& loggerName, const QString& message) {
    QMutexLocker locker(&g_mutex);
    if (levelValue(level) < levelValue(level_)) return;
    if (app_) writeTo(*app_, level, loggerName, message);
    // 本项目的 ERROR 也要进 error.log —— 与 Python 版「不设 propagate=False」
    // 的行为一致。
    if (error_ && levelValue(level) >= levelValue(QStringLiteral("ERROR")))
        writeTo(*error_, level, loggerName, message);
}

void Logger::detect(const QString& message) {
    QMutexLocker locker(&g_mutex);
    if (detect_) writeTo(*detect_, QStringLiteral("INFO"), QString(), message);
}

void Logger::error(const QString& loggerName, const QString& message) {
    QMutexLocker locker(&g_mutex);
    // 错误摘要同时进 app.log 与 error.log。
    if (app_) writeTo(*app_, QStringLiteral("ERROR"), loggerName, message);
    if (error_) writeTo(*error_, QStringLiteral("ERROR"), loggerName, message);
}

QString Logger::logDetection(const DetectionLogFields& fields) {
    const QString size =
        (fields.width > 0 && fields.height > 0)
            ? QStringLiteral("%1x%2").arg(fields.width).arg(fields.height)
            : QString();

    QString counts;
    for (auto it = fields.counts.cbegin(); it != fields.counts.cend(); ++it) {
        if (!counts.isEmpty()) counts += QLatin1Char(',');
        counts += QStringLiteral("%1:%2").arg(it.key()).arg(it.value());
    }

    QString message;
    message += QStringLiteral("result=") + fields.result;
    message += QStringLiteral(" image_id=") +
               (fields.imageId >= 0 ? QString::number(fields.imageId) : QStringLiteral("-"));
    message += QStringLiteral(" file=") + fields.fileName;
    message += QStringLiteral(" fmt=") + fmtField(fields.fileFormat);
    message += QStringLiteral(" size=") + size;
    message += QStringLiteral(" conf=") + fmtField(QVariant(fields.confThreshold));
    message += QStringLiteral(" model=") + fmtField(fields.model);
    message += QStringLiteral(" device=") + fmtField(fields.device);
    message += QStringLiteral(" infer_ms=") + fmtField(QVariant(fields.inferenceMs));
    message += QStringLiteral(" total_ms=") + fmtField(QVariant(fields.totalMs));
    message += QStringLiteral(" defects=") + QString::number(fields.detections);
    message += QStringLiteral(" counts=") + fmtField(counts);
    message += QStringLiteral(" operator=") + fmtField(fields.operatorName);
    if (!fields.error.isEmpty())
        message += QStringLiteral(" error=") +
                   fmtField(fields.error).replace(QLatin1Char(' '), QLatin1Char('_'));

    detect(message);
    if (fields.result != QLatin1String("OK")) {
        error(QStringLiteral("weldinspector.error"),
              QStringLiteral("检测失败 %1 result=%2 %3")
                  .arg(fields.fileName, fields.result,
                       fields.error.isEmpty() ? QStringLiteral("-") : fields.error));
    }
    return message;
}

void Logger::logBatchStart(int total, double confThreshold, const QString& model,
                           const QString& device) {
    app(QStringLiteral("INFO"), QStringLiteral("weldinspector.batch"),
        QStringLiteral("批次开始 张数=%1 阈值=%2 模型=%3 设备=%4")
            .arg(total)
            .arg(confThreshold, 0, 'f', 2)
            .arg(model.isEmpty() ? QStringLiteral("-") : model,
                 device.isEmpty() ? QStringLiteral("-") : device));
}

void Logger::logBatchDone(int ok, int failed, int defects, double elapsedMs, bool canceled) {
    app(QStringLiteral("INFO"), QStringLiteral("weldinspector.batch"),
        QStringLiteral("批次结束 成功=%1 失败=%2 缺陷总数=%3 耗时=%4s%5")
            .arg(ok)
            .arg(failed)
            .arg(defects)
            .arg(elapsedMs / 1000.0, 0, 'f', 1)
            .arg(canceled ? QStringLiteral("（已取消）") : QString()));
}

void Logger::logStartupInfo(const QString& appName, const QString& version,
                            const QString& dataDir) {
    app(QStringLiteral("INFO"), QStringLiteral("weldinspector.startup"),
        QStringLiteral("%1 v%2 启动 | Qt=%3 | 平台=%4 | 数据目录=%5 | 日志目录=%6")
            .arg(appName, version, QString::fromLatin1(qVersion()),
                 QSysInfo::prettyProductName(), dataDir,
                 dir_.isEmpty() ? QStringLiteral("-") : dir_));
}

void Logger::flushAll() {
    QMutexLocker locker(&g_mutex);
    for (Sink* sink : {app_.get(), detect_.get(), error_.get()}) {
        if (!sink || !sink->impl.open) continue;
        sink->impl.stream.flush();
    }
}

double nowMs() {
    static const QElapsedTimer timer = [] {
        QElapsedTimer t;
        t.start();
        return t;
    }();
    return static_cast<double>(timer.nsecsElapsed()) / 1.0e6;
}

QMap<QString, int> classCounts(const QStringList& classNames) {
    QMap<QString, int> counts;
    for (const QString& name : classNames) {
        const QString key = name.isEmpty() ? QStringLiteral("unknown") : name;
        counts[key] += 1;
    }
    return counts;
}

// ---------------------------------------------------------------------------
// 读取与维护（供 UI 用）
// ---------------------------------------------------------------------------

QVector<LogFileInfo> listLogFiles(const QString& logDir) {
    QVector<LogFileInfo> items;
    QDir dir(logDir);
    if (!dir.exists()) return items;

    const QFileInfoList files =
        dir.entryInfoList({QStringLiteral("*.log*")}, QDir::Files, QDir::Name);
    for (const QFileInfo& info : files) {
        // 类别按**去掉后缀的主名**判定，这样 app.log 与 app.log.2026-09-29
        // 都能归到 app 类别下。
        const QString stem = info.fileName().section(QLatin1Char('.'), 0, 0);
        QString category;
        for (const Category& item : logCategories()) {
            const QString base = QFileInfo(item.fileName).completeBaseName();
            if (base == stem) {
                category = item.key;
                break;
            }
        }
        if (category.isEmpty()) continue;

        LogFileInfo entry;
        entry.path = info.absoluteFilePath();
        entry.category = category;
        // 名字里出现第二个 '.' 就是轮转备份（app.log.2026-09-29）。
        entry.archived = info.fileName().count(QLatin1Char('.')) > 1;
        // ⚠️ Windows：文件仍被 Logger 的写句柄打开时，按路径查到的目录项大小
        //    可能是过期的（明明写进去了，QFileInfo 却报 0 字节）。打开一个读
        //    句柄再问 QFile::size()，拿的是文件句柄的真实长度 —— 跨平台都准。
        qint64 size = info.size();
        if (size == 0) {
            QFile probe(entry.path);
            if (probe.open(QIODevice::ReadOnly)) {
                size = probe.size();
                probe.close();
            }
        }
        entry.size = size;
        entry.modified =
            info.lastModified().toString(QLatin1String(kDateFormat));
        items.append(entry);
    }

    // 当前文件排最前，之后是轮转出来的按文件名倒序（= 日期倒序）。
    std::sort(items.begin(), items.end(), [](const LogFileInfo& a, const LogFileInfo& b) {
        if (a.archived != b.archived) return !a.archived;
        return QFileInfo(a.path).fileName() > QFileInfo(b.path).fileName();
    });
    return items;
}

QVector<LogEntry> readEntries(const QStringList& paths, int limit, const QStringList& levels,
                              const QString& keyword) {
    static const QRegularExpression lineRe(
        QStringLiteral("^(\\d{4}-\\d{2}-\\d{2} \\d{2}:\\d{2}:\\d{2}) \\[([A-Z]+)\\] (.*)$"));

    const QStringList wanted = [&levels] {
        QStringList out;
        for (const QString& level : levels) out << level.toUpper();
        return out;
    }();
    const QString needle = keyword.toLower();

    QVector<LogEntry> collected;
    for (const QString& path : paths) {
        if (collected.size() >= limit) break;
        QFileInfo info(path);
        if (!info.isFile()) continue;

        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
        QTextStream stream(&file);
        const QStringList lines = stream.readAll().split(QLatin1Char('\n'));
        file.close();

        // traceback 是续行（不带时间戳头）。倒序遍历时它们出现在所属记录
        // **之前**，所以先攒成 orphans，遇到下一条记录头再贴回去。
        QStringList orphans;
        int found = 0;
        const int budget = limit - collected.size();

        for (int i = lines.size() - 1; i >= 0; --i) {
            const QString line = lines.at(i).trimmed();
            const auto match = lineRe.match(line);
            if (!match.hasMatch()) {
                if (!line.isEmpty()) orphans.prepend(line);
                continue;
            }

            const QString time = match.captured(1);
            const QString tag = match.captured(2);
            const QString rest = match.captured(3);

            // 这行是记录头：它上面攒的续行都属于它。筛掉的记录其续行
            // 也要一起丢掉，不能错贴到更早的一条上。
            QStringList extra = orphans;
            orphans.clear();

            const bool isDetect = (tag == QLatin1String(kDetectTag));
            const QString level = isDetect ? QStringLiteral("INFO") : tag;
            // 只认五种已知级别（DETECT 除外），其余标签当续行处理。
            static const QSet<QString> knownLevels = {
                QStringLiteral("DEBUG"), QStringLiteral("INFO"), QStringLiteral("WARNING"),
                QStringLiteral("ERROR"), QStringLiteral("CRITICAL")};
            if (!isDetect && !knownLevels.contains(tag)) continue;
            if (!wanted.isEmpty() && !wanted.contains(level)) continue;
            if (!needle.isEmpty() && !line.toLower().contains(needle)) continue;

            QString source;
            QString text;
            if (isDetect) {
                source = QStringLiteral("detect");
                text = rest;
            } else {
                const int colon = rest.indexOf(QLatin1Char(':'));
                if (colon >= 0) {
                    source = rest.left(colon).trimmed();
                    text = rest.mid(colon + 1);
                } else {
                    source = QStringLiteral("-");
                    text = rest;
                }
                if (source.isEmpty()) source = QStringLiteral("-");
            }

            LogEntry entry;
            entry.time = time;
            entry.level = level;
            entry.source = source;
            entry.message = text.trimmed();
            if (!extra.isEmpty()) entry.message += QLatin1Char('\n') + extra.join(QLatin1Char('\n'));
            entry.path = path;
            collected.append(entry);

            if (++found >= budget) break;
        }
    }
    return collected;
}

QStringList readTail(const QString& path, int lines) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    QTextStream stream(&file);
    QStringList all = stream.readAll().split(QLatin1Char('\n'));
    file.close();
    while (!all.isEmpty() && all.last().isEmpty()) all.removeLast();
    if (all.size() > lines) all = all.mid(all.size() - lines);
    return all;
}

int clearLogs(const QString& logDir) {
    Logger::instance().flushAll();  // 先落盘，否则清完又被 flush 回来
    int cleared = 0;
    for (const LogFileInfo& info : listLogFiles(logDir)) {
        QFile file(info.path);
        // 截断而不是删除：见 logging.h 的说明。
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            file.close();
            ++cleared;
        }
    }
    return cleared;
}

void installCrashHandlers() {
    std::set_terminate([] {
        char buffer[4096];
        const std::exception_ptr error = std::current_exception();
        std::string message = "未捕获异常";
        if (error) {
            try {
                std::rethrow_exception(error);
            } catch (const std::exception& e) {
                message = e.what();
            } catch (...) {
                // 非 std::exception 类型，保留默认文案。
            }
        }
        const int written =
            std::snprintf(buffer, sizeof(buffer), "未捕获异常: %s", message.c_str());
        Logger::instance().error(QStringLiteral("weldinspector.crash"),
                                  QString::fromUtf8(buffer, written));
        std::abort();
    });
}

}  // namespace weld