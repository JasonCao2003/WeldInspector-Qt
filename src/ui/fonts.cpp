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

constexpr const char* kLogger = "weldinspector.ui.fonts";

QString g_resolved;

QList<int> g_bundledFontIds;

// 把字体设成应用默认字体，保持当前字号
void applyFont(QApplication* application, const QString& family) {
    if (application == nullptr || family.isEmpty()) return;
    int pointSize = application->font().pointSize();
    if (pointSize <= 0) pointSize = 10;
    application->setFont(QFont(family, pointSize));
}

}

const QStringList& preferredCjkFamilies() {
    static const QStringList kFamilies = {
        QStringLiteral("Microsoft YaHei"),
        QStringLiteral("微软雅黑"),
        QStringLiteral("PingFang SC"),
        QStringLiteral("Noto Sans CJK SC"),
        QStringLiteral("Source Han Sans SC"),
        QStringLiteral("WenQuanYi Micro Hei"),
        QStringLiteral("Noto Sans SC"),
        QStringLiteral("SimSun"),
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
    for (const int fontId : g_bundledFontIds) {
        QFontDatabase::removeApplicationFont(fontId);
    }
    g_bundledFontIds.clear();
}

QString ensureCjkFont(QApplication* app) {
    QApplication* application = app ? app : qobject_cast<QApplication*>(QCoreApplication::instance());
    if (application == nullptr) {
        return QString();
    }

    if (!g_resolved.isEmpty()) {
        applyFont(application, g_resolved);
        return g_resolved;
    }

    g_resolved = CjkFontManager::instance()->ensure(application);
    if (g_resolved.isEmpty()) {
        const QString dir = bundledFontDir();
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
    static CjkFontManager* kInstance = new CjkFontManager();
    return kInstance;
}

QString CjkFontManager::ensure(QApplication* app) {
    QApplication* application =
        app ? app : qobject_cast<QApplication*>(QCoreApplication::instance());
    if (application == nullptr) {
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

    for (const QString& family : preferred) {
        if (families.contains(family)) {
            Logger::instance().app(QStringLiteral("INFO"), QString::fromLatin1(kLogger),
                                   QStringLiteral("中文字体：使用系统字体 %1").arg(family));
            return family;
        }
    }

    const QString dir = bundledFontDir();
    if (QFileInfo::exists(dir)) {
        const QStringList entries = QDir(dir).entryList(QDir::Files, QDir::Name);
        for (const QString& entry : entries) {
            const QString lower = entry.toLower();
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

}
