// 程序入口 + CLI 分派 —— 对应 Python 版 weldinspector/__main__.py。
//
// 启动顺序刻意如此：
//   1. 先解析 CLI —— 动作类参数（--selftest / --detect / --version）**不能**
//      创建 QApplication，否则无界面调用会白等一个事件循环。
//   2. 建 QApplication + 注册中文字体（必须在建任何控件之前）。
//   3. 解析数据目录 → 建库 → 播种 → 才进 GUI。
//
// ⚠️ Windows 正式版是 GUI 子系统，**没有 stdout**。所有需要给脚本读的
//    结果一律走 --output / --selftest-json 文件出口。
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
#include "app/language.h"
#include "app/paths.h"
#include "core/decode.h"
#include "core/infer.h"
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

/// 打开数据库 + 播种的结果。
///
/// Repository **不可拷贝也不可赋值**（它只是持有 Database 引用 + 两个路径），
/// 所以用 unique_ptr 承载，而不是返回值。
struct AppContext {
    std::unique_ptr<Database> db;
    std::unique_ptr<Repository> repo;

    bool ok() const { return db != nullptr && repo != nullptr; }
};

/// 打开数据库、执行 schema、播种种子数据。失败时 db 为 nullptr。
AppContext openDatabase(const AppPaths& paths) {
    AppContext context;
    try {
        context.db = std::make_unique<Database>(paths.dbPath);
        context.db->initSchema();
        // ⚠️ 顺序很重要：repo 引用 db，所以 db 必须先建好。
        //    seed 需要 repo 的字段白名单 API，因此 repo 也要在播种前建。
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

/// --print-paths 的输出。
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
    line("沿用旧目录", AppPaths::legacyDataInUse() ? QStringLiteral("是") : QStringLiteral("否"));
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

/// 无界面推理一张图。返回退出码。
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
    if (threshold < 0.0)
        threshold =
            context.db->getSetting(QString::fromLatin1(kKeyConfThreshold), 0.25).toDouble();

    QFile file(options.detect);
    if (!file.open(QIODevice::ReadOnly)) {
        writeOutput(options, QStringLiteral("错误：无法读取 %1\n").arg(options.detect));
        return 2;
    }

    QStringList report;
    report << QStringLiteral("模型：%1").arg(onnxPath);
    report << QStringLiteral("图片：%1").arg(options.detect);
    report << QStringLiteral("阈值：%1").arg(threshold, 0, 'f', 2);

    try {
        OnnxDetector detector(onnxPath);
        report << QStringLiteral("类别：%1").arg(detector.classNames().join(QStringLiteral(", ")));
        report << QStringLiteral("EP  ：%1").arg(detector.providers());

        const DecodedImage decoded = decodeImage(file.readAll(), options.detect);
        DetectorPreprocess preprocess;
        const PreprocessResult batch = preprocess.process(decoded.image);
        // ⚠️ Repository::classNameMap() 返回 QMap<QString,qint64>，
        //    OnnxDetector::detect 要 QHash<QString,int> —— 容器模板不同，须转换。
        QHash<QString, int> classIdMap;
        const QMap<QString, qint64> names = repo.classNameMap();
        for (auto it = names.cbegin(); it != names.cend(); ++it)
            classIdMap.insert(it.key(), int(it.value()));

        const QVector<Detection> detections =
            detector.detect(batch, threshold, classIdMap);

        report << QStringLiteral("尺寸：%1×%2 (img %3×%4, canvas %5×%6)")
                      .arg(decoded.image.width())
                      .arg(decoded.image.height())
                      .arg(batch.imgW)
                      .arg(batch.imgH)
                      .arg(batch.canvasW)
                      .arg(batch.canvasH);
        report << QStringLiteral("检出：%1 个").arg(detections.size());
        for (const Detection& detection : detections) {
            report << QStringLiteral("  %1 conf=%2 box=(%3,%4,%5,%6) area=%7")
                          .arg(detection.className)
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

int run(int argc, char** argv) {
    QStringList arguments;
    arguments.reserve(argc);
    for (int i = 0; i < argc; ++i) arguments << QString::fromLocal8Bit(argv[i]);

    const CliOptions options = parseCli(arguments);

    // --help / 解析错误：不需要 QApplication，直接输出后退出。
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

    // --selftest 需要字体库，但不强制要窗口（CLI 场景常见离屏/无显示环境）。
    if (options.selftest) {
        if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
            qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
        }
        QApplication app(argc, argv);
        ensureCjkFont(&app);

        // 自检不需要完整 AppContext，但开着库才能读到 onnx_path 配置。
        AppContext context = openDatabase(paths);
        const QVector<Check> checks = runSelftest(paths, context.db.get());
        const QString text = formatSelftest(checks);

        // JSON 报告是给脚本读的接口，stdout 只是给人看的镜像。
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

    // ---- GUI ----
    QApplication app(argc, argv);
    // ⚠️ 必须在建任何控件之前注册中文字体，否则已建控件沿用旧字体。
    ensureCjkFont(&app);
    app.setApplicationName(kAppName);
    app.setApplicationVersion(QString::fromLatin1(kAppVersion));

    // ⚠️ 装翻译器必须在**建任何控件之前**：Qt 的翻译是在控件构造时
    //    通过 tr() 查表的，控件建好之后再装，已经建出来的文案不会回溯。
    //    这一步同时决定了 QMessageBox 按钮等 Qt 自带控件的语言。
    AppLanguage::install(app);

    AppContext context = openDatabase(paths);
    if (!context.ok()) {
        QTextStream(stderr) << QStringLiteral("无法打开数据库：%1").arg(paths.dbPath) << Qt::endl;
        return 2;
    }

    Logger::instance().logStartupInfo(kAppName,
                                      QString::fromLatin1(kAppVersion), paths.dataDir);
    if (AppPaths::legacyDataInUse()) {
        Logger::instance().app(QStringLiteral("WARNING"), QStringLiteral("weldinspector"),
                               QStringLiteral("沿用旧数据目录 %1（其中已有数据库，"
                                              "而用户数据目录还是空的）")
                                   .arg(paths.dataDir));
    }

    MainWindow window(paths, *context.db, *context.repo);
    window.show();
    return app.exec();
}

}  // namespace
}  // namespace weld

int main(int argc, char** argv) {
    return weld::run(argc, argv);
}