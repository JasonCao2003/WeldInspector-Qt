#pragma once

#include <QJsonObject>
#include <QString>
#include <QVector>

namespace weld {

class AppPaths;
class Database;

struct Check {
    QString name;
    bool ok = true;
    QString detail;
    bool fatal = false;
};

// 跑一遍自检
QVector<Check> runSelftest(const AppPaths& paths, Database* db = nullptr);

// 把结果压成可序列化结构（--selftest-json 的内容）
QJsonObject selftestReport(const QVector<Check>& checks);

// 把结果格式化成人看的文本（同时打到 stdout 与日志）
QString formatSelftest(const QVector<Check>& checks);

// 有致命项时返回非 0，否则 0
int selftestExitCode(const QVector<Check>& checks);

}