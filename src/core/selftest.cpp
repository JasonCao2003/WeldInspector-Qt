#include "core/selftest.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QJsonArray>
#include <QSysInfo>
#include <QTextStream>
#include <QTemporaryFile>

#include <cstdio>
#include <vector>

#include "app/config.h"
#include "app/logging.h"
#include "app/paths.h"
#include "core/decode.h"
#include "core/dicom_probe.h"
#include "core/infer.h"
#include "core/aaclip.h"
#include "db/database.h"

// ⚠️ 这里刻意**不 include GDCM 头文件**：自检的 DICOM 探针片是手写字节
//    构造的（见 buildProbeDicom），与 GDCM 版本无关。这样自检这条链路
//    不会因为目标平台的 GDCM 版本（UOS V20 是 2.6、Arch 是 3.2）而编译失败。
//    真正需要 GDCM 头文件的只有 decode.cpp。

namespace weld {
namespace {

/// Linux 产物的 glibc 下限（PRD NFR-4：glibc ≥ 2.28）。
///
/// ⚠️ 这只是**两道门槛里的第一道**。另一道是 libstdc++（GLIBCXX/CXXABI）：
///    Qt 6.5 官方二进制要 CXXABI_1.3.11、GDCM 要高到 GLIBCXX_3.4.26，
///    而 CentOS 8 / Debian 10 世代的 libstdc++ 只到 GLIBCXX_3.4.25。
///    所以产物必须「基座 glibc 2.28 + GDCM 用 GCC 8 自建」同时满足；
///    这条离线核查由 scripts/check-glibc-baseline.sh 在打包时把关，
///    运行时这个检查只能验 glibc 一侧。
constexpr int kMinGlibcMajor = 2;
constexpr int kMinGlibcMinor = 28;

/// 取 glibc 版本 (major, minor)；非 glibc 或读不到返回 false。
bool glibcVersion(int* major, int* minor) {
#if defined(Q_OS_LINUX) && defined(__GLIBC__)
    // 直接问运行时，比任何字符串启发式都可靠。
    *major = __GLIBC__;
    *minor = __GLIBC_MINOR__;
    return true;
#else
    Q_UNUSED(major);
    Q_UNUSED(minor);
    return false;
#endif
}

Check checkRuntime() {
    return {QStringLiteral("运行时"), true,
            QStringLiteral("Qt %1 | %2 | %3")
                .arg(QString::fromLatin1(qVersion()), QSysInfo::prettyProductName(),
                     QSysInfo::kernelVersion())};
}

Check checkPlatform() {
    QStringList bits;
    bits << QStringLiteral("%1 %2").arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture());

#ifdef Q_OS_WIN
    bits << QStringLiteral("Windows GUI 子系统（正式版无 stdout，结果走 --output 文件）");
#else
    int major = 0;
    int minor = 0;
    if (glibcVersion(&major, &minor)) {
        if (major < kMinGlibcMajor ||
            (major == kMinGlibcMajor && minor < kMinGlibcMinor)) {
            return {QStringLiteral("操作系统"), false,
                    QStringLiteral("%1 glibc %2.%3 < %4.%5（本产物在更老的系统上跑不起来）")
                        .arg(bits.first())
                        .arg(major)
                        .arg(minor)
                        .arg(kMinGlibcMajor)
                        .arg(kMinGlibcMinor),
                    true};
        }
        bits << QStringLiteral("glibc %1.%2").arg(major).arg(minor);
    } else {
        bits << QStringLiteral("glibc 未知");
    }
#endif
    return {QStringLiteral("操作系统"), true, bits.join(QStringLiteral(" | "))};
}

Check checkInferBackend() {
    const QStringList providers = availableProviders();
    if (providers.isEmpty()) {
        return {QStringLiteral("推理后端"), false,
                QStringLiteral("ONNX Runtime 未报告任何可用的 ExecutionProvider"), true};
    }

    QStringList accelerated;
    for (const QString& provider : providers) {
        if (provider != QStringLiteral("CPUExecutionProvider") &&
            provider != QStringLiteral("AzureExecutionProvider")) {
            accelerated << provider;
        }
    }

    if (!accelerated.isEmpty()) {
        return {QStringLiteral("推理后端"), true,
                QStringLiteral("%1，加速：%2")
                    .arg(onnxRuntimeVersion(), accelerated.join(QStringLiteral(", ")))};
    }

    // ⚠️ 只有 CPU 是**正常状态**，但要说清代价 —— 用户需要知道为什么慢。
    return {QStringLiteral("推理后端"), true,
            QStringLiteral("%1，仅 CPU（CPU 推理约 2.5~3 秒/张；需要 GPU 请换装 CUDA 版本）")
                .arg(onnxRuntimeVersion())};
}

/// 真解一张 DICOM —— 这是唯一可靠的判据。
///
/// 只看「库在不在」抓不到「GDCM 编进来了但缺 JPEG2000 codec」这种问题：
/// 未压缩的片子照样能解，直到现场来一张压缩片才炸。
///
/// 探针片由 buildProbeDicom() **手写字节**构造（不依赖 GDCM 版本，
/// 详见 core/dicom_probe.h 里那四个坑的说明），再真解一遍，
/// 至少验证「DICOM 读路径完整可用」。
Check checkCompressedDicom() {
#if !WELD_HAVE_GDCM
    return {QStringLiteral("压缩 DICOM 解码"), false,
            QStringLiteral("当前构建未启用 GDCM，.dcm 完全无法解码。"
                           "请安装 GDCM（Arch: sudo pacman -S gdcm）后重新编译"),
            true};
#else
    // 探针片手写字节构造（不用 GDCM 的 writer —— 2.6 与 3.2 的 writer API
    // 差异极大，而目标平台两者都有；手写字节与 GDCM 版本无关）。
    // ⚠️ 手写 DICOM 的四个坑（UL 是短 VR / 补齐字节要计入长度 /
    //    (0002,0001) 与 (0008,0018) 必填）全部记在 core/dicom_probe.h。
    const QByteArray dcm = buildProbeDicom();

    try {
        const DecodedImage decoded = decodeImage(dcm, QStringLiteral("probe.dcm"));
        if (decoded.image.isNull()) {
            return {QStringLiteral("压缩 DICOM 解码"), false,
                    QStringLiteral("解码结果为空"), true};
        }
        // 校验灰度不是恒定值 —— 恒定值说明 VOI 变换把动态范围压平了。
        int low = 255;
        int high = 0;
        for (int y = 0; y < decoded.image.height(); ++y) {
            const uchar* row = decoded.image.constScanLine(y);
            for (int x = 0; x < decoded.image.width(); ++x) {
                low = qMin(low, int(row[x * 3]));
                high = qMax(high, int(row[x * 3]));
            }
        }
        if (low == high) {
            return {QStringLiteral("压缩 DICOM 解码"), false,
                    QStringLiteral("解码结果异常（灰度恒为 %1）").arg(low), true};
        }
        return {QStringLiteral("压缩 DICOM 解码"), true,
                QStringLiteral("GDCM 可用，实测 %1×%2 灰度范围 %3~%4")
                    .arg(decoded.image.width())
                    .arg(decoded.image.height())
                    .arg(low)
                    .arg(high)};
    } catch (const std::exception& error) {
        return {QStringLiteral("压缩 DICOM 解码"), false,
                QStringLiteral("DICOM 解码实测失败：%1").arg(QString::fromUtf8(error.what())),
                true};
    }
#endif
}

Check checkDicomLibrary() {
#if WELD_HAVE_GDCM
    return {QStringLiteral("DICOM 解析库"), true,
            QStringLiteral("GDCM（已启用，支持 JPEG/JPEG-LS/JPEG2000/RLE，取决于构建选项）")};
#else
    return {QStringLiteral("DICOM 解析库"), false,
            QStringLiteral("未启用 GDCM"), true};
#endif
}

Check checkModel(const AppPaths& paths, Database* db) {
    QString configured;
    if (db != nullptr) {
        configured = db->getSetting(QString::fromLatin1(kKeyOnnxPath)).toString();
    }

    const QString found = paths.findAnyOnnx(configured);
    if (found.isEmpty()) {
        // 模型**不随程序包分发**（393MB），所以「还没装模型」是正常状态，
        // 不是故障。给出可执行的下一步，而不是只报「没找到」。
        return {QStringLiteral("模型权重"), false,
                QStringLiteral("未安装。已查找：%1、%2。用 --install-model <URL|路径> 安装，"
                               "或在「设置 → 模型管理」导入")
                    .arg(paths.modelsDir, paths.programModelsDir)};
    }

    const QFileInfo info(found);
    const qint64 sizeMb = info.size() / 1024 / 1024;
    QString note;
    try {
        const auto config=ModelConfig::fromJson(readModelMetadata(found));
        note=!config.clip ? QStringLiteral("（Faster R-CNN）") : config.clip->pixelThreshold ? QStringLiteral("（AA-CLIP，已配置像素阈值）")
                                   : QStringLiteral("（AA-CLIP，异常窗口待人工定位）");
    } catch (const std::exception& error) {
        return {QStringLiteral("模型权重"),false,QString::fromUtf8(error.what())};
    }
    return {QStringLiteral("模型权重"), true,
            QStringLiteral("%1（%2 MB）%3").arg(found).arg(sizeMb).arg(note)};
}

Check checkDataDir(const AppPaths& paths) {
    QDir dir;
    if (!dir.mkpath(paths.dataDir)) {
        return {QStringLiteral("数据目录可写"), false,
                QStringLiteral("无法创建 %1").arg(paths.dataDir), true};
    }
    const QString probe = paths.dataDir + QStringLiteral("/.write_test");
    QFile file(probe);
    if (!file.open(QIODevice::WriteOnly)) {
        return {QStringLiteral("数据目录可写"), false,
                QStringLiteral("%1：%2").arg(paths.dataDir, file.errorString()), true};
    }
    file.write("ok");
    file.close();
    QFile::remove(probe);
    return {QStringLiteral("数据目录可写"), true, paths.dataDir};
}

Check checkFont() {
    // 自检会在没有 QApplication 的环境下跑（CLI 路径），所以先确保字体库可用。
    const QStringList families = QFontDatabase::families();
    static const QStringList preferred = {
        QStringLiteral("Microsoft YaHei"), QStringLiteral("微软雅黑"),
        QStringLiteral("PingFang SC"), QStringLiteral("Noto Sans CJK SC"),
        QStringLiteral("Source Han Sans SC"), QStringLiteral("WenQuanYi Micro Hei"),
        QStringLiteral("Noto Sans SC"), QStringLiteral("SimSun")};
    for (const QString& family : preferred) {
        if (families.contains(family, Qt::CaseInsensitive))
            return {QStringLiteral("中文字体"), true, family};
    }
    // 随包字体：注册后字体库才看得到。
    const QString fontDir = AppPaths::resourcePath(QStringLiteral("assets/fonts"));
    QDir dir(fontDir);
    if (dir.exists()) {
        const QStringList files =
            dir.entryList({QStringLiteral("*.otf"), QStringLiteral("*.ttf"),
                           QStringLiteral("*.ttc")},
                          QDir::Files, QDir::Name);
        for (const QString& file : files) {
            const int id = QFontDatabase::addApplicationFont(dir.absoluteFilePath(file));
            if (id < 0) continue;
            const QStringList bundled = QFontDatabase::applicationFontFamilies(id);
            if (!bundled.isEmpty())
                return {QStringLiteral("中文字体"), true, bundled.first()};
        }
    }
    return {QStringLiteral("中文字体"), false,
            QStringLiteral("未找到中文字体，界面文字会显示成方框。已尝试：%1；"
                           "随包目录：%2（存在=%3）")
                .arg(preferred.join(QStringLiteral(", ")), fontDir,
                     dir.exists() ? QStringLiteral("是") : QStringLiteral("否"))};
}

}  // namespace

QVector<Check> runSelftest(const AppPaths& paths, Database* db) {
    QVector<Check> checks;
    checks << checkRuntime();
    checks << checkPlatform();
    checks << checkInferBackend();
    checks << checkCompressedDicom();
    checks << checkDicomLibrary();
    checks << checkModel(paths, db);
    checks << checkDataDir(paths);
    checks << checkFont();

    int fatal = 0;
    int warned = 0;
    for (const Check& check : checks) {
        if (check.ok) continue;
        if (check.fatal)
            ++fatal;
        else
            ++warned;
    }
    Logger::instance().app(
        QStringLiteral("INFO"), QStringLiteral("weldinspector.selftest"),
        QStringLiteral("环境自检：失败 %1 项，告警 %2 项").arg(fatal).arg(warned));
    for (const Check& check : checks) {
        if (!check.ok)
            Logger::instance().app(QStringLiteral("WARNING"),
                                   QStringLiteral("weldinspector.selftest"),
                                   QStringLiteral("自检未通过 %1：%2")
                                       .arg(check.name, check.detail));
    }
    return checks;
}

QJsonObject selftestReport(const QVector<Check>& checks) {
    QJsonArray array;
    int fatal = 0;
    int warned = 0;
    for (const Check& check : checks) {
        if (!check.ok) {
            if (check.fatal)
                ++fatal;
            else
                ++warned;
        }
        QJsonObject entry;
        entry.insert(QStringLiteral("name"), check.name);
        entry.insert(QStringLiteral("ok"), check.ok);
        entry.insert(QStringLiteral("fatal"), check.fatal);
        entry.insert(QStringLiteral("detail"), check.detail);
        array.append(entry);
    }

    QJsonObject report;
    report.insert(QStringLiteral("ok"), fatal == 0);
    report.insert(QStringLiteral("failed"), fatal);
    report.insert(QStringLiteral("warned"), warned);
    report.insert(QStringLiteral("checks"), array);
    return report;
}

QString formatSelftest(const QVector<Check>& checks) {
    int nameWidth = 0;
    for (const Check& check : checks) nameWidth = qMax(nameWidth, check.name.size());

    QStringList lines;
    lines << QString() << QStringLiteral("环境自检") << QStringLiteral("==============================================");
    for (const Check& check : checks) {
        const QString mark = check.ok ? QStringLiteral("✓")
                                      : (check.fatal ? QStringLiteral("✗") : QStringLiteral("!"));
        const QString suffix = (check.fatal && !check.ok) ? QStringLiteral("  [致命]") : QString();
        lines << QStringLiteral("  %1 %2  %3%4")
                     .arg(mark, check.name.leftJustified(nameWidth), check.detail, suffix);
    }
    int fatal = 0;
    int warned = 0;
    for (const Check& check : checks) {
        if (check.ok) continue;
        if (check.fatal)
            ++fatal;
        else
            ++warned;
    }
    lines << QStringLiteral("==============================================");
    lines << QStringLiteral("失败 %1 项，告警 %2 项").arg(fatal).arg(warned);
    if (warned > 0)
        lines << QStringLiteral("告警项不影响启动，但会影响现场效果（详见上方说明）");
    return lines.join(QLatin1Char('\n'));
}

int selftestExitCode(const QVector<Check>& checks) {
    for (const Check& check : checks)
        if (!check.ok && check.fatal) return 1;
    return 0;
}

}  // namespace weld
