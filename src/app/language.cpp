#include "app/language.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibraryInfo>
#include <QSettings>
#include <QTranslator>

#include <memory>

#include "app/logging.h"

namespace weld {
namespace {

constexpr const char* kLogger = "app.language";

/// QSettings 键。
constexpr const char* kLanguageKey = "ui/language";

/// 翻译文件的基名（不含语言后缀与扩展名）。
constexpr const char* kCatalogBase = "weldinspector";

/// 已安装的翻译器。
///
/// ⚠️ 必须是**静态**的：QTranslator 的生命周期要长于 QCoreApplication
///    的翻译生效期。装在栈上（或局部 unique_ptr）的话出了作用域就被
///    析构，installTranslator 装进去的是一块已释放的内存 —— 界面文案
///    会变成乱码或直接崩。
std::unique_ptr<QTranslator> g_translator;

/// 语言代码 → .qm 的文件名（不含目录）。
///
/// ⚠️ 语言代码里的连字符要换成下划线：界面与 QSettings 用 `zh-TW`
///    （BCP-47 的写法），而 Qt 的翻译文件名约定是 `_`（`zh_TW`）。
///    不换的话 `zh-TW` 会去找 `weldinspector_zh-TW.qm`，而磁盘上是
///    `weldinspector_zh_TW.qm` —— **英文能切、繁体切不了**，
///    而且日志里只会说「找不到翻译文件」，看不出是分隔符的问题。
QString catalogName(const QString& code) {
    QString normalized = code;
    normalized.replace(QLatin1Char('-'), QLatin1Char('_'));
    return QStringLiteral("%1_%2").arg(QString::fromLatin1(kCatalogBase), normalized);
}

}  // namespace

QStringList AppLanguage::candidates() {
    return {QStringLiteral("zh-CN"), QStringLiteral("zh-TW"), QStringLiteral("en")};
}

QString AppLanguage::displayName(const QString& code) {
    if (code == QLatin1String("zh-TW")) return QStringLiteral("繁體中文");
    if (code == QLatin1String("en")) return QStringLiteral("English");
    // zh-CN 与任何认不出的代码都回落到简体中文 —— 界面本身是中文写的，
    // 这是唯一「一定看得懂」的选项。
    return QStringLiteral("简体中文");
}

QString AppLanguage::codeForDisplayName(const QString& name) {
    for (const QString& code : candidates()) {
        if (displayName(code) == name) return code;
    }
    // 也接受直接传代码。
    if (candidates().contains(name)) return name;
    return {};
}

QString AppLanguage::current() {
    QSettings settings;
    const QString stored = settings.value(QString::fromLatin1(kLanguageKey)).toString();
    if (stored.isEmpty()) return QStringLiteral("zh-CN");

    // 设置了不认识的代码时回落，而不是返回空 —— 空会让界面顶着
    // 一个不存在的语言去查翻译表，结果一片原文。
    return candidates().contains(stored) ? stored : QStringLiteral("zh-CN");
}

void AppLanguage::setCurrent(const QString& code) {
    QSettings settings;
    settings.setValue(QString::fromLatin1(kLanguageKey),
                      candidates().contains(code) ? code : QStringLiteral("zh-CN"));
}

QStringList AppLanguage::searchPaths() {
    QStringList paths;
    const QString appDir = QCoreApplication::applicationDirPath();

    // 1) <可执行文件目录>/translations —— 打包后的形态
    paths << QDir(appDir).filePath(QStringLiteral("translations"));
    // 2) 构建树的形态：可执行在 build/，翻译在 build/translations/
    //    与 1) 相同，但显式再列一次以防有人把二进制放到 build/bin/。
    paths << QDir(appDir).filePath(QStringLiteral("../translations"));
    // 3) 源码树（开发期直接从 build/ 跑）
    paths << QDir(appDir).filePath(QStringLiteral("../translations"));
    // 4) Qt 自带的翻译目录（qtbase 的按钮文案，如 QDialogButtonBox）
    paths << QLibraryInfo::path(QLibraryInfo::TranslationsPath);
    return paths;
}

bool AppLanguage::install(QCoreApplication& app) {
    if (g_translator != nullptr) {
        app.removeTranslator(g_translator.get());
        g_translator.reset();
    }

    const QString code = current();
    if (code == QLatin1String("zh-CN")) {
        return false;
    }

    const QString name = catalogName(code);
    bool loaded = false;

    for (const QString& directory : searchPaths()) {
        const QString candidate = QDir(directory).filePath(name + QStringLiteral(".qm"));
        if (!QFileInfo::exists(candidate)) continue;

        auto translator = std::make_unique<QTranslator>();
        // ⚠️ load() 只能调**一次**。第二次调用同一个 QTranslator 会返回
        //    false（Qt 认为已经加载过），若把返回值直接接进 if，就会
        //    出现「第一次明明成功、整体却判失败」这种极难查的错。
        //    要打印结果就先存进变量再判断。
        const bool ok = translator->load(candidate);
        if (ok) {
            g_translator = std::move(translator);
            app.installTranslator(g_translator.get());

            static std::unique_ptr<QTranslator> qtTranslator;
            qtTranslator = std::make_unique<QTranslator>();
            const QString qtName =
                code.startsWith(QLatin1String("zh"))
                    ? (code == QLatin1String("zh-TW") ? QStringLiteral("qt_zh_TW")
                                                      : QStringLiteral("qt_zh_CN"))
                    : QStringLiteral("qt_") + code;
            if (qtTranslator->load(qtName,
                                   QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
                app.installTranslator(qtTranslator.get());
            } else {
                qtTranslator.reset();
            }

            loaded = true;
            break;
        }
    }

    if (!loaded) {
        Logger::instance().app(
            QStringLiteral("WARNING"), QString::fromLatin1(kLogger),
            QStringLiteral("未找到语言 %1 的翻译文件 %2.qm（搜索路径：%3），界面将保持中文")
                .arg(code, name, searchPaths().join(QStringLiteral(" / "))));
        return false;
    }

    Logger::instance().app(QStringLiteral("INFO"), QString::fromLatin1(kLogger),
                           QStringLiteral("已加载界面语言 %1（%2）").arg(code, name));
    return true;
}

}  // namespace weld