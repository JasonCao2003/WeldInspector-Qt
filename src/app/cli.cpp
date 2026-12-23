#include "app/cli.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QTextStream>

#include "app/config.h"

namespace weld {

QString cliHelp() {
    return QStringLiteral(
        "焊缝智能评片系统 v%1\n"
        "\n"
        "用法：weldinspector [选项]\n"
        "\n"
        "路径\n"
        "  --data-dir <目录>        指定数据目录（数据库/原图/导出/日志）\n"
        "  --migrate-from <目录>   从另一个数据目录迁移数据\n"
        "  --print-paths           打印实际使用的各路径后退出\n"
        "\n"
        "自检\n"
        "  --selftest              跑环境自检（9 项）\n"
        "  --selftest-json <文件>  自检结果写入 JSON 文件\n"
        "\n"
        "模型\n"
        "  --install-model <路径>      安装 Faster R-CNN 或 AA-CLIP ONNX 及同目录元数据\n"
        "  --model-sha256 <哈希>      校验模型（不匹配则拒绝安装）\n"
        "\n"
        "无界面推理\n"
        "  --cropped                已裁焊缝图，跳过焊缝定位\n"
        "  --detect <图片>          对单张图片跑一次推理，不启动界面\n"
        "  --detect-conf <0~1>      检测阈值（默认由模型决定）\n"
        "  --model <文件|目录>      指定推理用模型（默认按设置项解析）\n"
        "\n"
        "输出\n"
        "  --output <文件>          把结果写入文件（Windows GUI 版无 stdout，\n"
        "                           验收脚本必须读这个文件）\n"
        "  --version                打印版本后退出\n"
        "  -h, --help               显示本帮助\n")
        .arg(QString::fromLatin1(kAppVersion));
}

QString envDataDir() {
    return QString::fromLocal8Bit(qgetenv(kEnvDataDir));
}

CliOptions parseCli(const QStringList& arguments) {
    CliOptions options;

    auto takeValue = [&arguments](int& index, const QString& flag, QString* out,
                                  QString* error) -> bool {
        if (index + 1 >= arguments.size()) {
            *error = QStringLiteral("参数 %1 缺少取值").arg(flag);
            return false;
        }
        *out = arguments.at(++index);
        return true;
    };

    for (int i = 1; i < arguments.size(); ++i) {
        const QString arg = arguments.at(i);
        QString value;
        QString error;

        if (arg == QLatin1String("--data-dir")) {
            if (!takeValue(i, arg, &options.dataDir, &error)) {
                options.error = error;
                return options;
            }
            options.gui = false;
        } else if (arg == QLatin1String("--migrate-from")) {
            if (!takeValue(i, arg, &options.migrateFrom, &error)) {
                options.error = error;
                return options;
            }
            options.gui = false;
        } else if (arg == QLatin1String("--print-paths")) {
            options.printPaths = true;
            options.gui = false;
        } else if (arg == QLatin1String("--selftest")) {
            options.selftest = true;
            options.gui = false;
        } else if (arg == QLatin1String("--selftest-json")) {
            if (!takeValue(i, arg, &options.selftestJson, &error)) {
                options.error = error;
                return options;
            }
            options.gui = false;
        } else if (arg == QLatin1String("--output")) {
            if (!takeValue(i, arg, &options.outputFile, &error)) {
                options.error = error;
                return options;
            }
        } else if (arg == QLatin1String("--install-model")) {
            if (!takeValue(i, arg, &options.installModel, &error)) {
                options.error = error;
                return options;
            }
            options.gui = false;
        } else if (arg == QLatin1String("--model-sha256")) {
            if (!takeValue(i, arg, &options.modelSha256, &error)) {
                options.error = error;
                return options;
            }
            options.gui = false;
        } else if (arg == QLatin1String("--cropped")) {
            options.cropped = true;
        } else if (arg == QLatin1String("--detect")) {
            if (!takeValue(i, arg, &options.detect, &error)) {
                options.error = error;
                return options;
            }
            options.gui = false;
        } else if (arg == QLatin1String("--detect-conf")) {
            if (!takeValue(i, arg, &value, &error)) {
                options.error = error;
                return options;
            }
            bool ok = false;
            options.detectConf = value.toDouble(&ok);
            if (!ok || options.detectConf < 0.0 || options.detectConf > 1.0) {
                options.error = QStringLiteral("--detect-conf 需要 0~1 之间的数值，收到 %1").arg(value);
                return options;
            }
            options.gui = false;
        } else if (arg == QLatin1String("--model")) {
            if (!takeValue(i, arg, &options.detectModel, &error)) {
                options.error = error;
                return options;
            }
            options.gui = false;
        } else if (arg == QLatin1String("--version") || arg == QLatin1String("-v")) {
            options.version = true;
            options.gui = false;
        } else if (arg == QLatin1String("--help") || arg == QLatin1String("-h")) {
            options.help = true;
            options.gui = false;
        } else {
            // ⚠️ 不静默吞掉：敲错 flag 却没报错，用户会以为参数生效了。
            options.error = QStringLiteral("未知参数：%1（用 --help 查看用法）").arg(arg);
            options.gui = false;
            return options;
        }
    }
    return options;
}

bool writeOutput(const CliOptions& options, const QString& text) {
    if (options.outputFile.isEmpty()) return false;
    const QString target = QFileInfo(options.outputFile).absoluteFilePath();
    QDir().mkpath(QFileInfo(target).absolutePath());
    // QSaveFile 原子写：脚本可能在我们写完之前就来读。
    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    file.write(text.toUtf8());
    return file.commit();
}

}  // namespace weld
