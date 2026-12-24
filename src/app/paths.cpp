#include "app/paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>

#include "app/config.h"

#if defined(Q_OS_MACOS)
#include <mach-o/dyld.h>
#endif

#if defined(Q_OS_WIN)
#include <windows.h>
#endif

namespace weld {
namespace {

constexpr const char* kSettingsOrg = "WeldInspector";
constexpr const char* kSettingsApp = "WeldInspector";

// 返回读写用户数据目录配置的 QSettings
QSettings dataDirSettings() {
    return QSettings(QSettings::IniFormat, QSettings::UserScope,
                     QString::fromLatin1(kSettingsOrg), QString::fromLatin1(kSettingsApp));
}

// 递归复制目录（Qt 无内置跨盘复制，搬迁时用）
bool copyDirectoryRecursively(const QString& from, const QString& to) {
    if (!QDir().mkpath(to)) return false;
    const QDir source(from);
    const QFileInfoList entries = source.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    for (const QFileInfo& entry : entries) {
        const QString target = to + QLatin1Char('/') + entry.fileName();
        if (entry.isDir()) {
            if (!copyDirectoryRecursively(entry.absoluteFilePath(), target)) return false;
        } else if (!QFile::copy(entry.absoluteFilePath(), target)) {
            return false;
        }
    }
    return true;
}

// 无 QCoreApplication 时解析可执行文件目录（先 /proc/self/exe 再 argv[0]，避免启动器别名）
QString executableDirFallback() {
#if defined(Q_OS_LINUX)
    const QString exe = QFileInfo(QStringLiteral("/proc/self/exe")).symLinkTarget();
    if (!exe.isEmpty()) return QFileInfo(exe).absolutePath();
#elif defined(Q_OS_MACOS)
    char buffer[1024] = {0};
    uint32_t size = sizeof(buffer);
    if (_NSGetExecutablePath(buffer, &size) == 0 && buffer[0] != '\0') {
        return QFileInfo(QString::fromLocal8Bit(buffer)).absolutePath();
    }
#elif defined(Q_OS_WIN)
    wchar_t path[MAX_PATH * 4] = {0};
    const DWORD capacity = static_cast<DWORD>(sizeof(path) / sizeof(path[0]));
    const DWORD length = GetModuleFileNameW(nullptr, path, capacity);
    if (length > 0 && length < capacity) {
        return QFileInfo(QString::fromWCharArray(path, static_cast<int>(length)))
            .absolutePath();
    }
#endif
    const QString fromQt = QCoreApplication::applicationFilePath();
    if (!fromQt.isEmpty()) return QFileInfo(fromQt).absolutePath();
    return QDir::currentPath();
}

}

// 返回可执行文件所在目录（无 QCoreApplication 时不能调 applicationDirPath()，否则平台插件路径缓存成空致崩）
QString AppPaths::appDir() {
    if (QCoreApplication::instance() != nullptr) {
        return QCoreApplication::applicationDirPath();
    }
    return executableDirFallback();
}

// 读取用户配置的数据目录路径
QString AppPaths::configuredDataDir() {
    QSettings settings = dataDirSettings();
    return settings.value(QString::fromLatin1(kKeyDataDir)).toString().trimmed();
}

// 写入（或清除）用户配置的数据目录路径
void AppPaths::setConfiguredDataDir(const QString& dir) {
    QSettings settings = dataDirSettings();
    if (dir.trimmed().isEmpty()) {
        settings.remove(QString::fromLatin1(kKeyDataDir));
        return;
    }
    settings.setValue(QString::fromLatin1(kKeyDataDir), QDir(dir).absolutePath());
}

// 把数据目录搬迁到新位置，失败返回错误文案
QString AppPaths::moveDataDirectory(const QString& from, const QString& to) {
    const QString src = QDir(from).absolutePath();
    const QString dst = QDir(to).absolutePath();
    if (src.isEmpty() || dst.isEmpty()) return QStringLiteral("目录路径为空。");
    if (src == dst) return QStringLiteral("新旧数据目录相同。");
    if (dst.startsWith(src + QLatin1Char('/')))
        return QStringLiteral("新目录不能位于原数据目录内部。");
    if (src.startsWith(dst + QLatin1Char('/')))
        return QStringLiteral("原数据目录不能位于新目录内部。");

    const QDir sourceDir(src);
    if (!sourceDir.exists()) return QStringLiteral("原数据目录不存在：%1").arg(src);

    const QDir targetDir(dst);
    if (!targetDir.exists() && !QDir().mkpath(dst))
        return QStringLiteral("无法创建新目录：%1").arg(dst);

    const QFileInfoList existing = targetDir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    if (!existing.isEmpty()) return QStringLiteral("新目录不是空的：%1").arg(dst);

    const QFileInfoList items = sourceDir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    for (const QFileInfo& item : items) {
        const QString source = item.absoluteFilePath();
        const QString target = dst + QLatin1Char('/') + item.fileName();
        if (QFile::rename(source, target)) continue;

        if (item.isDir()) {
            if (!copyDirectoryRecursively(source, target))
                return QStringLiteral("复制目录失败：%1").arg(item.fileName());
            if (!QDir(source).removeRecursively())
                return QStringLiteral("已复制但无法删除原目录：%1").arg(item.fileName());
        } else {
            if (!QFile::copy(source, target))
                return QStringLiteral("复制文件失败：%1").arg(item.fileName());
            if (!QFile::remove(source))
                return QStringLiteral("已复制但无法删除原文件：%1").arg(item.fileName());
        }
    }
    return {};
}

// 按候选路径查找资源文件，返回第一个存在的路径
QString AppPaths::resourcePath(const QString& relative) {
    QStringList candidates;
#ifdef Q_OS_WIN
    candidates << appDir() + QStringLiteral("/_internal");
#endif
    candidates << appDir();
#ifdef WELD_RESOURCE_DIR
    candidates << QStringLiteral(WELD_RESOURCE_DIR);
#endif
    candidates << appDir() + QStringLiteral("/../src/resources");
    candidates << appDir() + QStringLiteral("/../share/weldinspector");
    candidates << appDir() + QStringLiteral("/../share/weldinspector/resources");

    for (const QString& base : candidates) {
        const QString candidate = base + QLatin1Char('/') + relative;
        if (QFileInfo::exists(candidate)) return candidate;
    }
    return candidates.last() + QLatin1Char('/') + relative;
}

// 解析并创建应用路径（数据目录/DB/模型目录等）
AppPaths AppPaths::create(const QString& dataDirOverride) {
    AppPaths paths;
    paths.root = appDir();

    QString resolved;

    if (!dataDirOverride.isEmpty()) {
        resolved = QDir(dataDirOverride).absolutePath();
    } else {
        const QString fromEnv =
            QString::fromLocal8Bit(qgetenv(kEnvDataDir));
        if (!fromEnv.isEmpty()) {
            resolved = QDir(fromEnv).absolutePath();
        } else {
            const QString configured = configuredDataDir();
            if (!configured.isEmpty()) {
                resolved = QDir(configured).absolutePath();
            } else {
                const QDir programDir(paths.root);
                if (programDir.dirName().compare(QStringLiteral("bin"), Qt::CaseInsensitive) == 0) {
                    resolved = QDir::cleanPath(programDir.filePath(QStringLiteral("../data")));
                } else {
                    resolved = programDir.filePath(QStringLiteral("data"));
                }
            }
        }
    }

    paths.dataDir = resolved;
    paths.dbPath = resolved + QLatin1Char('/') + QLatin1String(kDbFileName);
    paths.modelsDir = resolved + QStringLiteral("/models");
    paths.programModelsDir = paths.root + QStringLiteral("/models");
    paths.ensure();
    return paths;
}

// 确保各数据子目录存在
void AppPaths::ensure() const {
    for (const QString& directory :
         {dataDir, imagesDir(), previewsDir(), exportsDir(), modelsDir, logsDir()}) {
        QDir().mkpath(directory);
    }
}

// 把 ONNX 相对路径解析成绝对路径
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

// 在所有已知位置找任意一个 ONNX 模型
QString AppPaths::findAnyOnnx(const QString& configured) const {
    const QString resolved = resolveOnnx(configured);
    if (!resolved.isEmpty()) return resolved;

    for (const QString& directory : {modelsDir, programModelsDir}) {
        QDir dir(directory);
        if (!dir.exists()) continue;
        const QStringList found =
            dir.entryList({QStringLiteral("*.onnx")}, QDir::Files, QDir::Name);
        for (const auto& name : found)
            if (name.compare("weld_obb.onnx", Qt::CaseInsensitive)!=0) return dir.absoluteFilePath(name);
    }
    return {};
}

}
