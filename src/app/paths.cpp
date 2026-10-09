#include "app/paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include "app/config.h"

#if defined(Q_OS_MACOS)
#include <mach-o/dyld.h>
#endif

namespace weld {
namespace {

/// 本次运行是否沿用了老数据目录。由 resolveDataDir() 写入。
bool g_legacyInUse = false;

bool hasDatabase(const QString& directory) {
    return QFileInfo::exists(directory + QStringLiteral("/") + QLatin1String(kDbFileName));
}

/// 没有 QCoreApplication 时解析可执行文件所在目录。
///
/// 见 appDir() 的注释：不能提前碰 applicationDirPath()。
/// 顺序上刻意**先 /proc/self/exe 再 argv[0]**：argv[0] 在某些启动器
/// （桌面项、python -m、snap）下是别名而非真实路径，会解析到不存在的目录。
QString executableDirFallback() {
#if defined(Q_OS_LINUX)
    // /proc/self/exe 是内核给的**真实**路径，符号链接已全部解析 ——
    // 直接 dirname 它，不能用 QFileInfo(...).absolutePath() 去消链接。
    const QString exe = QFileInfo(QStringLiteral("/proc/self/exe")).symLinkTarget();
    if (!exe.isEmpty()) return QFileInfo(exe).absolutePath();
#elif defined(Q_OS_MACOS)
    // macOS 没有 /proc。_NSGetExecutablePath 需要先取缓冲区长度，
    // 写死 1024 会在超长路径下截断。
    char buffer[1024] = {0};
    uint32_t size = sizeof(buffer);
    if (_NSGetExecutablePath(buffer, &size) == 0 && buffer[0] != '\0') {
        return QFileInfo(QString::fromLocal8Bit(buffer)).absolutePath();
    }
#endif
    // 兜底：applicationFilePath() 在无 QCoreApplication 时返回空串，
    // 这时退到 cwd（相对路径程序的行为），而不是返回空目录 ——
    // 空目录会让所有候选路径都拼成 "/xxx"，比 cwd 更难排查。
    const QString fromQt = QCoreApplication::applicationFilePath();
    if (!fromQt.isEmpty()) return QFileInfo(fromQt).absolutePath();
    return QDir::currentPath();
}

}  // namespace

QString AppPaths::appDir() {
    // ⚠️ **不能无条件用 QCoreApplication::applicationDirPath()。**
    //
    //    --selftest 这条路径上，AppPaths::create() 是在 QApplication
    //    **构造之前**被调用的（main.cpp 里为了先解析 CLI）。而在
    //    QCoreApplication 还不存在时调 applicationDirPath()，Qt 会：
    //      1. 打印 "Please instantiate the QApplication object first"；
    //      2. 用一个**空的** app dir 初始化 libraryPaths()。
    //    第 2 点是致命的：libraryPaths() 之后被缓存下来，于是
    //    QApplication 构造时按这个空路径去找平台插件，得到
    //        qt.qpa.plugin: Could not find the Qt platform plugin "offscreen" in ""
    //    然后 qFatal → SIGABRT。表现为「--selftest 一跑就 core dump」。
    //
    //    所以：QCoreApplication 存在就用它（onefile 模式下它才指向正确的
    //    解包目录）；不存在就直接从 /proc/self/exe（Linux）或
    //    argv[0]（兜底）解析可执行文件路径。
    if (QCoreApplication::instance() != nullptr) {
        // 打包后不能用可执行文件所在目录之外的推导：onefile 模式下
        // applicationDirPath() 指向解包出来的临时目录，退出即删 —— 数据会跟着消失。
        return QCoreApplication::applicationDirPath();
    }
    return executableDirFallback();
}

QString AppPaths::userDataDir() {
    QString base;
#ifdef Q_OS_WIN
    // %LOCALAPPDATA% 而不是 %APPDATA%：后者是漫游配置，
    // 影像副本动辄几个 GB，不该跟着漫游。
    base = qEnvironmentVariable("LOCALAPPDATA");
    if (base.isEmpty())
        base = QDir::homePath() + QStringLiteral("/AppData/Local");
#else
    base = qEnvironmentVariable("XDG_DATA_HOME");
    if (base.isEmpty())
        base = QDir::homePath() + QStringLiteral("/.local/share");
#endif
    return base + QLatin1Char('/') + QLatin1String(kAppSlug);
}

QString AppPaths::legacyDataDir() {
    return appDir() + QStringLiteral("/data");
}

bool AppPaths::legacyDataInUse() {
    return g_legacyInUse;
}

QString AppPaths::resourcePath(const QString& relative) {
    QStringList candidates;
#ifdef Q_OS_WIN
    candidates << appDir() + QStringLiteral("/_internal");
#endif
    candidates << appDir();
    // 源码树：CMake 指定的资源目录（开发运行）。
#ifdef WELD_RESOURCE_DIR
    candidates << QStringLiteral(WELD_RESOURCE_DIR);
#endif
    candidates << appDir() + QStringLiteral("/../src/resources");
    // 打包后的 FHS 布局：
    //   bin/weldinspector  →  share/weldinspector/resources/...  (schema.sql)
    //                         share/weldinspector/assets/...     (随包字体等)
    // 两个根都要试：Instal.cmake 把资源放在 share/weldinspector/ 下，
    // 其中 schema.sql 在 resources/ 子目录，而 assets/ 直接挂在根上。
    candidates << appDir() + QStringLiteral("/../share/weldinspector");
    candidates << appDir() + QStringLiteral("/../share/weldinspector/resources");

    for (const QString& base : candidates) {
        const QString candidate = base + QLatin1Char('/') + relative;
        if (QFileInfo::exists(candidate)) return candidate;
    }
    // 找不到时返回**最后一个**候选而不是抛异常 —— 让调用方能把这个路径
    // 直接报给用户，比一句「找不到资源」有用得多。
    return candidates.last() + QLatin1Char('/') + relative;
}

AppPaths AppPaths::create(const QString& dataDirOverride) {
    AppPaths paths;
    paths.root = appDir();

    QString resolved;
    g_legacyInUse = false;

    if (!dataDirOverride.isEmpty()) {
        resolved = QDir(dataDirOverride).absolutePath();
    } else {
        const QString fromEnv =
            QString::fromLocal8Bit(qgetenv(kEnvDataDir));
        if (!fromEnv.isEmpty()) {
            resolved = QDir(fromEnv).absolutePath();
        } else {
            resolved = userDataDir();
            const QString legacy = legacyDataDir();
            // 老目录里有库、而用户目录还是空的 → 沿用老目录。
            // 升级后别让用户的数据凭空「消失」。
            if (legacy != resolved && hasDatabase(legacy) && !hasDatabase(resolved)) {
                g_legacyInUse = true;
                resolved = legacy;
            }
        }
    }

    paths.dataDir = resolved;
    paths.dbPath = resolved + QLatin1Char('/') + QLatin1String(kDbFileName);
    // 模型放用户目录，不跟程序目录走：模型近 400MB，不随包分发，
    // 既然要单独拷贝/下载，落点就必须是可写位置。
    paths.modelsDir = resolved + QStringLiteral("/models");
    paths.programModelsDir = paths.root + QStringLiteral("/models");
    paths.ensure();
    return paths;
}

void AppPaths::ensure() const {
    for (const QString& directory :
         {dataDir, imagesDir(), previewsDir(), exportsDir(), modelsDir, logsDir()}) {
        QDir().mkpath(directory);
    }
}

QString AppPaths::resolveOnnx(const QString& onnxPath) const {
    if (onnxPath.isEmpty()) return {};
    QFileInfo info(onnxPath);
    if (info.isAbsolute())
        return info.exists() ? info.absoluteFilePath() : QString();

    for (const QString& base :
         {modelsDir, programModelsDir, root, dataDir}) {
        const QString candidate = base + QLatin1Char('/') + onnxPath;
        if (QFileInfo::exists(candidate)) return QFileInfo(candidate).absoluteFilePath();
    }
    return {};
}

QString AppPaths::findAnyOnnx(const QString& configured) const {
    const QString resolved = resolveOnnx(configured);
    if (!resolved.isEmpty()) return resolved;

    // 扫目录兜底：配置指向 weld_detector.onnx、但用户把模型下载成
    // weld_detector_v2.onnx 时，不该报「没有模型」。
    for (const QString& directory : {modelsDir, programModelsDir}) {
        QDir dir(directory);
        if (!dir.exists()) continue;
        const QStringList found =
            dir.entryList({QStringLiteral("*.onnx")}, QDir::Files, QDir::Name);
        if (!found.isEmpty()) return dir.absoluteFilePath(found.first());
    }
    return {};
}

}  // namespace weld