#pragma once

#include <QString>
#include <QStringList>

namespace weld {

class AppPaths;

struct CliOptions {
    bool gui = true;

    QString dataDir;
    QString migrateFrom;
    bool printPaths = false;

    bool selftest = false;
    QString selftestJson;

    QString outputFile;

    QString installModel;
    QString modelSha256;

    QString detect;
    double detectConf = -1.0;
    QString detectModel;
    bool cropped = false;

    bool version = false;
    bool help = false;

    QString error;
};

// 解析 argv（不含程序名）
CliOptions parseCli(const QStringList& arguments);

// 帮助文本
QString cliHelp();

// 写文本到 outputFile（未指定时返回 false 表示「写不了」）
bool writeOutput(const CliOptions& options, const QString& text);

// 读环境变量里的数据目录（--data-dir 之外的第二优先级）
QString envDataDir();

}
