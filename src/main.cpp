#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTextStream>

#include <iostream>

#include "app/cli.h"
#include "app/config.h"
#include "app/logging.h"
#include "app/paths.h"
#include "core/decode.h"
#include "core/infer.h"
#include "core/weld_locator.h"
#include "core/labelme_json.h"
#include "core/model_install.h"
#include "core/preprocess.h"
#include "core/rules.h"
#include "core/selftest.h"
#include "db/database.h"
#include "db/repository.h"
#include "db/seed.h"
#include "ui/fonts.h"
#include "ui/main_window.h"

namespace weld {
namespace {

struct AppContext {
    std::unique_ptr<Database> db;
    std::unique_ptr<Repository> repo;

    bool ok() const { return db != nullptr && repo != nullptr; }
};

// ❗ 打开数据目录下的 SQLite，初始化表结构和默认数据，并创建供主窗口和页面共用的 Repository。
AppContext openDatabase(const AppPaths& paths) {
    AppContext context;
    try {
        context.db = std::make_unique<Database>(paths.dbPath);
        context.db->initSchema();
        context.repo = std::make_unique<Repository>(*context.db, paths.dataDir);
        seedIfEmpty(*context.db, context.repo.get());
    } catch (const std::exception& error) {
        Logger::instance().app(QStringLiteral("ERROR"), QStringLiteral("weldinspector"),
                               QStringLiteral("打开数据库失败：%1")
                                   .arg(QString::fromUtf8(error.what())));
        context.db.reset();
        context.repo.reset();
    }
    return context;
}

// print-paths 的输出
QString buildPathsReport(const AppPaths& paths) {
    QStringList lines;
    auto line = [&lines](const char* label, const QString& value) {
        lines << QStringLiteral("%1: %2").arg(QString::fromUtf8(label), value);
    };
    line("程序目录", paths.root);
    line("数据目录", paths.dataDir);
    line("数据库", paths.dbPath);
    line("模型目录", paths.modelsDir);
    line("程序模型目录", paths.programModelsDir);
    line("图片目录", paths.imagesDir());
    line("展示图目录", paths.previewsDir());
    line("导出目录", paths.exportsDir());
    line("日志目录", paths.logsDir());
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

// ❗ CLI 单图检测复用解码和模型推理，检测结果写入命令输出。
int runHeadlessDetect(const CliOptions& options, const AppPaths& paths) {
    AppContext context = openDatabase(paths);
    if (!context.ok()) {
        writeOutput(options, QStringLiteral("错误：无法打开数据库\n"));
        return 2;
    }
    Repository& repo = *context.repo;

    const QString configured =
        context.db->getSetting(QString::fromLatin1(kKeyOnnxPath)).toString();
    QString onnxPath = options.detectModel.isEmpty()
                           ? paths.findAnyOnnx(configured)
                           : paths.resolveOnnx(options.detectModel);
    if (onnxPath.isEmpty()) {
        writeOutput(options, QStringLiteral("错误：未找到模型，请先 --install-model\n"));
        return 2;
    }

    double threshold = options.detectConf;

    QFile file(options.detect);
    if (!file.open(QIODevice::ReadOnly)) {
        writeOutput(options, QStringLiteral("错误：无法读取 %1\n").arg(options.detect));
        return 2;
    }

    QStringList report;
    report << QStringLiteral("模型：%1").arg(onnxPath);
    report << QStringLiteral("图片：%1").arg(options.detect);


    try {
        OnnxDetector detector(onnxPath);
        report << QStringLiteral("类别：%1").arg(detector.classNames().join(QStringLiteral(", ")));
        report << QStringLiteral("EP  ：%1").arg(detector.providers());

        const DecodedImage decoded = decodeImage(file.readAll(), options.detect);
        if (options.detectConf < 0) threshold = detector.imageThreshold();
        report << detector.modelDescription();
        report << QStringLiteral("检测阈值：%1").arg(threshold, 0, 'f', 6);
        QHash<QString, int> classIdMap;
        const QMap<QString, qint64> names = repo.classNameMap();
        for (auto it = names.cbegin(); it != names.cend(); ++it)
            classIdMap.insert(it.key(), int(it.value()));

        QVector<Detection> detections;
        const auto locatorPath=paths.resolveOnnx("weld_obb.onnx");
        if (!options.cropped && !locatorPath.isEmpty()) {
            WeldLocator locator(locatorPath);
            int count=0;
            detections=locator.detect(decoded.image,detector,threshold,classIdMap,&count);
            report << QStringLiteral("定位焊缝：%1 条").arg(count);
        } else {
            report << QStringLiteral("已裁图模式，跳过焊缝定位");
            detections =
            detector.detect(decoded.image, threshold, classIdMap);
        }

        report << QStringLiteral("原图尺寸：%1×%2").arg(decoded.image.width()).arg(decoded.image.height());
        report << QStringLiteral("检出：%1 个").arg(detections.size());
        for (const Detection& detection : detections) {
            report << QStringLiteral("  %1 conf=%2 box=(%3,%4,%5,%6) area=%7")
                          .arg(detection.weldIndex ? QStringLiteral("焊缝 %1 ").arg(detection.weldIndex)+detection.className : detection.className)
                          .arg(detection.confidence, 0, 'f', 4)
                          .arg(detection.x1, 0, 'f', 1)
                          .arg(detection.y1, 0, 'f', 1)
                          .arg(detection.x2, 0, 'f', 1)
                          .arg(detection.y2, 0, 'f', 1)
                          .arg(detection.area, 0, 'f', 1);
        }
        writeOutput(options, report.join(QLatin1Char('\n')) + QLatin1Char('\n'));
        return 0;
    } catch (const std::exception& error) {
        report << QStringLiteral("错误：%1").arg(QString::fromUtf8(error.what()));
        writeOutput(options, report.join(QLatin1Char('\n')) + QLatin1Char('\n'));
        return 1;
    }
}

// ❗ 解析命令行和数据目录，分派 CLI 命令，桌面模式初始化数据库后创建 MainWindow 并启动 Qt 事件循环。
int run(int argc, char** argv) {
    QStringList arguments;
    arguments.reserve(argc);
    for (int i = 0; i < argc; ++i) arguments << QString::fromLocal8Bit(argv[i]);

    const CliOptions options = parseCli(arguments);

    if (options.help) {
        const QString text = cliHelp();
        writeOutput(options, text);
        if (options.outputFile.isEmpty()) {
            QTextStream out(stdout);
            out << text;
            out.flush();
        }
        return 0;
    }
    if (!options.error.isEmpty()) {
        const QString text = QStringLiteral("参数错误：") + options.error + QLatin1Char('\n');
        writeOutput(options, text);
        if (options.outputFile.isEmpty()) {
            QTextStream out(stderr);
            out << text;
            out.flush();
        }
        return 2;
    }
    if (options.version) {
        const QString text = QStringLiteral("%1 %2\n")
                                 .arg(kAppName,
                                      QString::fromLatin1(kAppVersion));
        writeOutput(options, text);
        if (options.outputFile.isEmpty()) {
            QTextStream out(stdout);
            out << text;
            out.flush();
        }
        return 0;
    }

    const AppPaths paths = AppPaths::create(options.dataDir);
    Logger::instance().setup(paths.logsDir());
    installCrashHandlers();

    if (options.printPaths) {
        const QString text = buildPathsReport(paths);
        writeOutput(options, text);
        if (options.outputFile.isEmpty()) {
            QTextStream out(stdout);
            out << text;
            out.flush();
        }
        return 0;
    }

    if (options.selftest) {
        if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
            qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
        }
        QApplication app(argc, argv);
        ensureCjkFont(&app);

        AppContext context = openDatabase(paths);
        const QVector<Check> checks = runSelftest(paths, context.db.get());
        const QString text = formatSelftest(checks);

        if (!options.selftestJson.isEmpty()) {
            QFile jsonFile(options.selftestJson);
            if (jsonFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                jsonFile.write(QJsonDocument(selftestReport(checks)).toJson(
                    QJsonDocument::Indented));
            }
        }
        writeOutput(options, text + QLatin1Char('\n'));
        if (options.outputFile.isEmpty()) {
            QTextStream out(stdout);
            out << text << Qt::endl;
            out.flush();
        }
        return selftestExitCode(checks);
    }

    if (!options.installModel.isEmpty()) {
        QCoreApplication app(argc, argv);
        AppContext context = openDatabase(paths);
        const InstallResult result =
            installModel(options.installModel, paths, context.db.get(), context.repo.get(),
                         options.modelSha256);
        const QString text = result.ok
                                 ? QStringLiteral("安装成功：%1\n大小：%2 字节\nsha256：%3\n")
                                       .arg(result.installedPath)
                                       .arg(result.bytes)
                                       .arg(result.sha256)
                                 : QStringLiteral("安装失败：%1\n").arg(result.message);
        writeOutput(options, text);
        if (options.outputFile.isEmpty()) {
            QTextStream out(result.ok ? stdout : stderr);
            out << text;
            out.flush();
        }
        return result.ok ? 0 : 1;
    }

    if (!options.detect.isEmpty()) {
        QCoreApplication app(argc, argv);
        return runHeadlessDetect(options, paths);
    }

    QApplication app(argc, argv);
    ensureCjkFont(&app);
    app.setApplicationName(kAppName);
    app.setApplicationVersion(QString::fromLatin1(kAppVersion));

    AppContext context = openDatabase(paths);
    if (!context.ok()) {
        QTextStream(stderr) << QStringLiteral("无法打开数据库：%1").arg(paths.dbPath) << Qt::endl;
        return 2;
    }

    Logger::instance().logStartupInfo(kAppName,
                                      QString::fromLatin1(kAppVersion), paths.dataDir);

    MainWindow window(paths, *context.db, *context.repo);
    window.show();
    return app.exec();
}

}
}

int main(int argc, char** argv) {
    return weld::run(argc, argv);
}
