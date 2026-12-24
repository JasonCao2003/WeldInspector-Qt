#include <QtTest>

#include <QDirIterator>
#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QVector>
#include <QVector>
#include <QSet>
#include <QString>
#include <QStringList>

#include <algorithm>

class EncodingGuardTest : public QObject {
    Q_OBJECT

private slots:
    void noLatin1DecodingOfNamedNonAsciiConstants();
    void noLatin1DecodingOfNonAsciiLiterals();
    void sourceFilesAreValidUtf8();

private:
    static QStringList sourceFiles();
    // 一个字符串字面量里含非 ASCII 时报一行说明
    static QString describe(const QString& path, const QString& text, int at, const QString& why,
                            const QString& fix);
};

QStringList EncodingGuardTest::sourceFiles() {
    QStringList files;
    QDirIterator it(QStringLiteral(ROOT_SRC), {"*.cpp", "h"}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (path.contains(QStringLiteral("/build/")) ||
            path.contains(QStringLiteral("mocs_compilation"))) {
            continue;
        }
        files << path;
    }
    return files;
}

QString EncodingGuardTest::describe(const QString& path, const QString& text, int at,
                                    const QString& why, const QString& fix) {
    const int line = text.left(at).count(QLatin1Char('\n')) + 1;
    return QStringLiteral("%1:%2  %3\n    改法：%4")
        .arg(path)
        .arg(line)
        .arg(why, fix);
}

namespace {

// 字符串字面量里含非 ASCII 时返回 true
bool hasNonAscii(const QString& literal) {
    return std::any_of(literal.begin(), literal.end(),
                       [](QChar c) { return c.unicode() >= 128; });
}

// 逐个取出 text 里的字符串字面量（含 captured(1) 为字面量正文）
QVector<QPair<int, QString>> stringLiterals(const QString& text) {
    static const QRegularExpression literal(QStringLiteral("\"((?:[^\"\\\\]|\\\\.)*)\""));
    QVector<QPair<int, QString>> out;
    auto matches = literal.globalMatch(text);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        out.append({match.capturedStart(1), match.captured(1)});
    }
    return out;
}

// 这个字面量是否被安全的包装器紧贴着包住
bool hasSafePrefix(const QString& before) {
    static const QStringList safe = {
        QStringLiteral("QStringLiteral"), QStringLiteral("QLatin1String"),
        QStringLiteral("fromUtf8"),      QStringLiteral("tr"),
        QStringLiteral("_L"),            QStringLiteral("u8"),
    };
    QString tail = before;
    while (!tail.isEmpty() &&
           (tail.back() == QLatin1Char(' ') || tail.back() == QLatin1Char('\t') ||
            tail.back() == QLatin1Char('\n') || tail.back() == QLatin1Char('\r') ||
            tail.back() == QLatin1Char('(') || tail.back() == QLatin1Char('{') ||
            tail.back() == QLatin1Char('}') || tail.back() == QLatin1Char(',') ||
            tail.back() == QLatin1Char('=') || tail.back() == QLatin1Char('"'))) {
        tail.chop(1);
    }
    for (const QString& prefix : safe) {
        if (tail.endsWith(prefix)) return true;
    }
    return false;
}

}


void EncodingGuardTest::noLatin1DecodingOfNamedNonAsciiConstants() {
    const QStringList files = sourceFiles();
    QVERIFY2(!files.isEmpty(), "没找到任何源文件 —— ROOT_SRC 配错了？");

    QHash<QString, QString> contents;
    for (const QString& path : files) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) continue;
        contents.insert(path, QString::fromUtf8(file.readAll()));
    }

    static const QRegularExpression declRe(
        QStringLiteral("\\bchar\\s*\\*\\s*(\\w+)\\s*=\\s*\"([^\"]*)\""));
    QSet<QString> nonAsciiNames;
    for (auto it = contents.constBegin(); it != contents.constEnd(); ++it) {
        auto matches = declRe.globalMatch(it.value());
        while (matches.hasNext()) {
            const QRegularExpressionMatch match = matches.next();
            if (hasNonAscii(match.captured(2))) nonAsciiNames.insert(match.captured(1));
        }
    }

    if (nonAsciiNames.isEmpty()) {
        qInfo("未发现含非 ASCII 的具名 const char* 常量");
        return;
    }

    const QStringList decoders = {QStringLiteral("fromLatin1"), QStringLiteral("QLatin1String")};
    QStringList violations;
    for (auto it = contents.constBegin(); it != contents.constEnd(); ++it) {
        for (const QString& decoder : decoders) {
            for (const QString& name : nonAsciiNames) {
                static const QStringList cached = {};
                Q_UNUSED(cached);
                const QRegularExpression useRe(
                    QStringLiteral("\\b%1\\(\\s*%2\\s*\\)").arg(decoder, name));
                auto matches = useRe.globalMatch(it.value());
                while (matches.hasNext()) {
                    const QRegularExpressionMatch match = matches.next();
                    violations << describe(it.key(), it.value(), match.capturedStart(),
                                           QStringLiteral("%1(%2)：常量含非 ASCII，源文件是 UTF-8，"
                                                          "%1 按 Latin-1 解码会产生乱码")
                                               .arg(decoder, name),
                                           QStringLiteral("把常量声明成 `inline const QString X = "
                                                          "QStringLiteral(\"...\")`，调用点直接用 X。"));
                }
            }
        }
    }

    QVERIFY2(violations.isEmpty(),
             qPrintable(QStringLiteral("以下用法会产生界面乱码：\n\n%1")
                            .arg(violations.join(QStringLiteral("\n\n")))));
}


void EncodingGuardTest::noLatin1DecodingOfNonAsciiLiterals() {
    QStringList violations;
    static const QStringList decoders = {QStringLiteral("fromLatin1"),
                                         QStringLiteral("QLatin1String")};

    for (const QString& path : sourceFiles()) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) continue;
        const QString text = QString::fromUtf8(file.readAll());

        for (const auto& literal : stringLiterals(text)) {
            if (!hasNonAscii(literal.second)) continue;

            const QString window = text.left(literal.first).right(64);
            bool directlyDecoded = false;
            QString decoderName;
            for (const QString& decoder : decoders) {
                const int at = window.lastIndexOf(decoder + QLatin1Char('('));
                if (at < 0) continue;
                QString between = window.mid(at + decoder.size() + 1);
                while (!between.isEmpty() &&
                       (between.back() == QLatin1Char(' ') || between.back() == QLatin1Char('\t') ||
                        between.back() == QLatin1Char('\n') || between.back() == QLatin1Char('"'))) {
                    between.chop(1);
                }
                if (between.isEmpty()) {
                    directlyDecoded = true;
                    decoderName = decoder;
                    break;
                }
            }
            if (!directlyDecoded) continue;

            violations << describe(path, text, literal.first,
                                   QStringLiteral("含中文的字面量被直接交给 %1(...) 解码")
                                       .arg(decoderName),
                                   QStringLiteral("改成 QStringLiteral(\"...\")。确需 Latin-1 时，"
                                                  "该常量本来就不该有中文。"));
        }
    }

    QVERIFY2(violations.isEmpty(),
             qPrintable(QStringLiteral("以下用法会产生界面乱码：\n\n%1")
                            .arg(violations.join(QStringLiteral("\n\n")))));
}


void EncodingGuardTest::sourceFilesAreValidUtf8() {
    QStringList bad;
    for (const QString& path : sourceFiles()) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) continue;
        const QString text = QString::fromUtf8(file.readAll());
        file.close();
        const int replacements = text.count(QChar(0xFFFD));
        if (replacements > 0) {
            bad << QStringLiteral("%1: %2 个非法 UTF-8 序列（源文件编码坏了）")
                    .arg(path)
                    .arg(replacements);
        }
    }
    QVERIFY2(bad.isEmpty(), qPrintable(bad.join(QLatin1Char('\n'))));
}

QTEST_MAIN(EncodingGuardTest)
#include "tst_encoding.moc"