#include "ui/fonts.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>

#include "app/logging.h"
#include "app/paths.h"

namespace weld {
namespace {

/// 与 Python 版 `logs.get_logger("weldinspector.ui.fonts")` 对应。
constexpr const char* kLogger = "weldinspector.ui.fonts";

/// 解析结果缓存（free function 版的那份）。
///
/// ⚠️ 只缓存**成功**：一款都没找到时保持空串，下一次调用会重新试一遍。
///    这样「启动时字体还没装好、装完后再进设置页」能自愈 —— 与 Python 版
///    `if _resolved is not None: return` 的判据一致。
QString g_resolved;

/// 注册出来的应用字体 id。
///
/// QFontDatabase 自己持有字体，理论上不记也行；但**反注册**
/// （removeApplicationFont）必须拿到 id，而 resetCjkFontCache() 要用它把状态
/// 清干净 —— 否则测试里「重置后应当找不到随包字体」这条会假失败（字体还留在
/// QFontDatabase 里）。
QList<int> g_bundledFontIds;

/// 把字体设成应用默认字体，保持当前字号。
///
/// ⚠️ `font().pointSize()` 在「按像素设的字体」下返回 -1，Python 版靠
///    `or 10` 兜底；这里显式写成 `<= 0`，顺带把 0 也挡住。
void applyFont(QApplication* application, const QString& family) {
    if (application == nullptr || family.isEmpty()) return;
    int pointSize = application->font().pointSize();
    if (pointSize <= 0) pointSize = 10;
    application->setFont(QFont(family, pointSize));
}

}  // namespace

const QStringList& preferredCjkFamilies() {
    // 函数内 static：避免全局静态的初始化顺序问题（其他 TU 可能先跑）。
    static const QStringList kFamilies = {
        QStringLiteral("Microsoft YaHei"),      // Windows 系统自带
        QStringLiteral("微软雅黑"),            // 同一款字体的中文名，部分系统只认这个
        QStringLiteral("PingFang SC"),         // macOS 自带
        QStringLiteral("Noto Sans CJK SC"),    // Linux 常见
        QStringLiteral("Source Han Sans SC"),  // 随包那份（思源黑体）
        QStringLiteral("WenQuanYi Micro Hei"), // 老国产发行版
        QStringLiteral("Noto Sans SC"),        // 精简版 Noto
        QStringLiteral("SimSun"),              // 宋体，最后的兜底
    };
    return kFamilies;
}

QString bundledFontDir() {
    return AppPaths::resourcePath(QString::fromLatin1(kBundledFontRelative));
}

QString resolvedCjkFont() {
    return g_resolved;
}

void resetCjkFontCache() {
    g_resolved.clear();
    CjkFontManager::instance()->reset();
    // 顺手把随包字体反注册，让「重置 = 回到没注册过字体」这个语义成立。
    // 不反注册的话，再调一次 ensureCjkFont() 会命中上轮留在
    // QFontDatabase 里的家族名，测不出「系统没装 CJK 字体」这条路径。
    for (const int fontId : g_bundledFontIds) {
        QFontDatabase::removeApplicationFont(fontId);
    }
    g_bundledFontIds.clear();
}

QString ensureCjkFont(QApplication* app) {
    QApplication* application = app ? app : qobject_cast<QApplication*>(QCoreApplication::instance());
    if (application == nullptr) {
        // 连 QApplication 都没有（无 GUI 的命令行路径）：既没注册也没默认值
        // 可设，直接放弃。与 Python 版 `application is None: return None` 一致。
        return QString();
    }

    if (!g_resolved.isEmpty()) {
        // 缓存命中：仍然把字体设到 app 上 —— 保证「先调过一次、后创建的
        // QApplication」这种少见顺序也能拿到中文字体。setFont 幂等。
        applyFont(application, g_resolved);
        return g_resolved;
    }

    g_resolved = CjkFontManager::instance()->ensure(application);
    if (g_resolved.isEmpty()) {
        // bundledFontDir() 每次都要探最多 3 个候选路径的 exists()，别在一条
        // 日志里调三次。
        const QString dir = bundledFontDir();
        // 一个中文字体都没找到。**不抛异常**：界面难看总比起不来强，
        // 而且这台机器多半是环境本身有问题，日志里会记下来。
        Logger::instance().app(QStringLiteral("ERROR"), QString::fromLatin1(kLogger),
                               QStringLiteral("未找到任何中文字体，界面可能显示方框。"
                                              "已尝试：%1；随包目录：%2（存在=%3）")
                                   .arg(preferredCjkFamilies().join(QStringLiteral(", ")),
                                        dir,
                                        QFileInfo::exists(dir) ? QStringLiteral("是")
                                                               : QStringLiteral("否")));
        return QString();
    }
    return g_resolved;
}

CjkFontManager* CjkFontManager::instance() {
    // 故意 new 出来不 delete：QObject 析构要跑在 GUI 线程，静态析构顺序
    // 在 Qt 里不可靠，泄漏一个几十字节的对象比踩这个坑划算。
    static CjkFontManager* kInstance = new CjkFontManager();
    return kInstance;
}

QString CjkFontManager::ensure(QApplication* app) {
    QApplication* application =
        app ? app : qobject_cast<QApplication*>(QCoreApplication::instance());
    if (application == nullptr) {
        // 没有 QApplication 就**什么都没试过**，不发 fontResolved ——
        // 那个信号的语义是「解析流程跑完了，结果是这个」。
        return QString();
    }

    const QString family = resolve();
    emit fontResolved(family);
    if (family.isEmpty()) {
        return QString();
    }
    applyFont(application, family);
    return family;
}

QString CjkFontManager::resolve() {
    const QStringList families = QFontDatabase::families();
    const QStringList& preferred = preferredCjkFamilies();

    // 1) 系统里已经有了，直接用（省掉解析十几 MB 字体文件）。
    for (const QString& family : preferred) {
        if (families.contains(family)) {
            Logger::instance().app(QStringLiteral("INFO"), QString::fromLatin1(kLogger),
                                   QStringLiteral("中文字体：使用系统字体 %1").arg(family));
            return family;
        }
    }

    // 2) 没有，注册随包的那份。
    const QString dir = bundledFontDir();
    if (QFileInfo::exists(dir)) {
        // 按文件名排序，保证多份字体时选中的那一份是稳定的（与 Python 版
        // `sorted(font_dir.iterdir())` 一致 —— 大小写敏感，别加 IgnoreCase）。
        // 只取文件：目录里可能混着子目录。
        const QStringList entries = QDir(dir).entryList(QDir::Files, QDir::Name);
        for (const QString& entry : entries) {
            const QString lower = entry.toLower();
            // 只认字体文件：目录里可能混着 LICENSE.txt。
            if (!lower.endsWith(QStringLiteral(".otf")) && !lower.endsWith(QStringLiteral(".ttc")) &&
                !lower.endsWith(QStringLiteral(".ttf"))) {
                continue;
            }
            const QString path = dir + QLatin1Char('/') + entry;
            const int fontId = QFontDatabase::addApplicationFont(path);
            if (fontId < 0) {
                Logger::instance().app(
                    QStringLiteral("WARNING"), QString::fromLatin1(kLogger),
                    QStringLiteral("字体文件注册失败（格式可能不支持）：%1").arg(path));
                continue;
            }
            g_bundledFontIds.append(fontId);
            const QStringList added = QFontDatabase::applicationFontFamilies(fontId);
            if (added.isEmpty()) {
                continue;
            }
            Logger::instance().app(QStringLiteral("INFO"), QString::fromLatin1(kLogger),
                                   QStringLiteral("中文字体：注册随包字体 %1 -> %2")
                                       .arg(path, added.first()));
            return added.first();
        }
    }
    return QString();
}

}  // namespace weld
