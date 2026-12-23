// 命令行参数解析 —— 对应 Python 版 weldinspector/__main__.py 与 output.py。
//
// 保留的能力（便于验收与现场无界面使用）：
//     --data-dir  --migrate-from  --print-paths
//     --selftest  --selftest-json  --output
//     --install-model  --model-sha256
//     --detect  --detect-conf  --version
//
// ⚠️ **未知参数不能静默吞掉**：现场敲错一个 flag 却没有报错，
//    用户会以为「参数生效了」。要么明确报错，要么原样透传给 Qt。
#pragma once

#include <QString>
#include <QStringList>

namespace weld {

class AppPaths;

struct CliOptions {
    /// 要显示 GUI（没有任何动作类参数时为 true）。
    bool gui = true;

    // -- 路径 -------------------------------------------------------------
    QString dataDir;
    QString migrateFrom;
    bool printPaths = false;

    // -- 自检 -------------------------------------------------------------
    bool selftest = false;
    QString selftestJson;

    // -- 输出 -------------------------------------------------------------
    /// 所有文本输出重定向到此文件。**Windows GUI 版没有 stdout**，
    /// 验收脚本必须靠这个文件判成败。
    QString outputFile;

    // -- 模型 -------------------------------------------------------------
    QString installModel;
    QString modelSha256;

    // -- 无界面推理 -------------------------------------------------------
    QString detect;
    double detectConf = -1.0;
    QString detectModel;
    bool cropped = false;

    bool version = false;
    bool help = false;

    /// 解析失败时的信息（help 时是帮助文本）。
    QString error;
};

/// 解析 argv（不含程序名）。失败时填 ``options.error``。
CliOptions parseCli(const QStringList& arguments);

/// 帮助文本。
QString cliHelp();

/// 写文本到 outputFile（未指定时返回 false 表示「写不了」）。
bool writeOutput(const CliOptions& options, const QString& text);

/// 读环境变量里的数据目录（--data-dir 之外的第二优先级）。
QString envDataDir();

}  // namespace weld
