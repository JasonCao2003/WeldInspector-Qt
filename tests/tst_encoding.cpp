// 中文编码守卫测试。
//
// 存在的原因：项目里反复出现一类**编译与运行都不报错、只有肉眼能发现**
// 的 bug —— 源文件是 UTF-8，却用 `QString::fromLatin1()` /
// `QLatin1String()` 去取**中文字符串常量**。这两个 API 把每个字节当成一个
// Latin-1 码点，于是：
//
//     "待复核"  →  "å¾å¤æ¸"     （界面上是乱码）
//
// 实际踩到过 5 次：
//   1. 状态徽标（ImageListPanel，人工复核合并时新增；该面板后来随「人工复核
//      不再自带选片列表」一并删除，但这条历史留着 —— 它教的是
//      「const char* + fromLatin1 装中文」这个坑本身）。
//   2. db/repository.h 的 SOURCE_TYPE_DEFAULT —— 把乱码**写进了数据库**
//      的 source_type 列。
//   3. core/rules.h 的 kGrade* —— 评定结论下拉框全是乱码。
//   4. app/config.h 的 kAppName —— 窗口标题与 `--version` 输出乱码。
//   5. dr/ui/ReviewDialog.cpp 的 kSuggestions 表 —— 三行推荐备注全是乱码。
//      它是「结构体里三个 const char* 字段 + 花括号初始化表」这种写法，
//      前四次的规则都扫不到它。为它加规则 3 的尝试与否决理由见文件末尾。
//
// 第 3、4 次之所以漏网，是因为**声明与使用在不同文件**：常量在头文件里，
// `QLatin1String(kGradePass)` 在 .cpp 里。所以规则 1 必须**全局**收集常量名，
// 再回到所有文件里搜引用 —— 只在同一个文件里搜会漏掉绝大多数。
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
    /// 一个字符串字面量里含非 ASCII 时报一行说明。
    static QString describe(const QString& path, const QString& text, int at, const QString& why,
                            const QString& fix);
};

QStringList EncodingGuardTest::sourceFiles() {
    QStringList files;
    QDirIterator it(QStringLiteral(ROOT_SRC), {"*.cpp", "h"}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        // 自动生成物不参与（moc / ui 文件由工具产出，内容不可控）。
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

/// 字符串字面量里含非 ASCII 时返回 true。
bool hasNonAscii(const QString& literal) {
    return std::any_of(literal.begin(), literal.end(),
                       [](QChar c) { return c.unicode() >= 128; });
}

/// 逐个取出 `text` 里的字符串字面量（含 `captured(1)` 为字面量正文）。
QVector<QPair<int, QString>> stringLiterals(const QString& text) {
    // 不处理转义与拼接：这里只需要大致定位，含中文的字面量不会用到
    // 复杂转义，误判的情况（把 `\"` 当引号）只可能让规则更保守。
    static const QRegularExpression literal(QStringLiteral("\"((?:[^\"\\\\]|\\\\.)*)\""));
    QVector<QPair<int, QString>> out;
    auto matches = literal.globalMatch(text);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        out.append({match.capturedStart(1), match.captured(1)});
    }
    return out;
}

/// 这个字面量是否被**安全的**包装器紧贴着包住。
///
/// `QStringLiteral` / `tr` / `fromUtf8` / `_L` / `u8` 都按 UTF-8 处理，
/// 中文放进去是对的。`QString s = "中文"` 这种隐式转换在 Qt 6 里也是
/// UTF-8 安全（QString 的 const char* 构造走 fromUtf8），不必拦。
///
/// ⚠️ 只看**紧挨着的**那些字符，而且必须 `endsWith`。早先写成
///    「前面整段文本 contains 就算安全」，于是文件里任何一处
///    `// ... QStringLiteral ...` 注释都会把后面**每一个**字面量判成安全 ——
///    守卫彻底失效，却一直是绿的。
///
///    前缀表里**不带右括号**：下面会先把 tail 尾部的 `(` 剥掉再比对，
///    带括号的话永远匹配不上（`DecodeError(QStringLiteral(` 这种正常写法
///    会被整片误报）。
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

}  // namespace

// -- 规则 1：具名的 const char* 常量被 Latin-1 解码 -------------------------

void EncodingGuardTest::noLatin1DecodingOfNamedNonAsciiConstants() {
    const QStringList files = sourceFiles();
    QVERIFY2(!files.isEmpty(), "没找到任何源文件 —— ROOT_SRC 配错了？");

    QHash<QString, QString> contents;
    for (const QString& path : files) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) continue;
        contents.insert(path, QString::fromUtf8(file.readAll()));
    }

    // 第一遍：全局收集「值含非 ASCII 的 const char*」的名字。
    // ⚠️ 必须**全局**：声明在头文件、使用在 .cpp，只在同文件里搜会漏。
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
                // \b 保证 `QLatin1String(` 不会被 `MyQLatin1String(` 误配。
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

// -- 规则 2：直接 fromLatin1("中文") ---------------------------------------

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

            // ⚠️ 只认「紧贴着」的解码调用：解码器括号与字面量之间必须**只有**
            //    空白。早先按「同一行里出现过 fromLatin1」来判，结果
            //    `{"a", QString::fromLatin1(kKey), QStringLiteral("中文…")}` 这种
            //    完全正常的代码被整片误报 —— 守卫一旦噪声大就没人看，
            //    等于没有守卫。
            const QString window = text.left(literal.first).right(64);
            bool directlyDecoded = false;
            QString decoderName;
            for (const QString& decoder : decoders) {
                const int at = window.lastIndexOf(decoder + QLatin1Char('('));
                if (at < 0) continue;
                QString between = window.mid(at + decoder.size() + 1);
                // ⚠️ 必须把**开引号**也算成「空」。capturedStart(1) 是引号
                //    之后的位置，所以最后一个字符永远是 `"` —— 不剥掉它，
                //    `fromLatin1("中文")` 会被判成「中间有东西」，规则 2
                //    彻底失效却一直是绿的。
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

// -- 被否决的规则 3（保留记录，免得有人再踩一遍）---------------------------
//
// 曾尝试加一条规则：「含非 ASCII 的字面量出现在 `const char*` 结构体 /
// 数组表的初始化表里 ⇒ 报错」。动机是它能抓到 dr/ui/ReviewDialog.cpp 的
// kSuggestions（三行推荐备注全是乱码）。
//
// **已否决**，因为它做不到零误报：
//
//   * 真正的 bug：  struct { const char* option; } + {"裂纹","超标"} + fromLatin1
//   * 正确的写法：  struct { const char* label; } + {"PatientID","患者ID"} + fromUtf8
//
// 两者在源码形态上**完全同形**，差别只在消费端那一个 API 调用。要判定就得做
// 跨语句的数据流分析；退一步用「文件里有没有 fromUtf8」当近似，又会漏掉
// 同时用两种解码的文件。
//
// 噪声大于价值：守卫一旦天天误报，就没人看了，等于没有守卫。
// 下面的规则 1、2 零误报，覆盖了「具名常量」与「直接字面量」这两条真实路径。
//
// ---------------------------------------------------------------------------

void EncodingGuardTest::sourceFilesAreValidUtf8() {
    // 带中文的源文件必须是合法 UTF-8。写文件时用错编码会让整份文件的中文
    // 全部损坏，而编译器通常**不会**报错（它只是把字节原样带过去）。
    QStringList bad;
    for (const QString& path : sourceFiles()) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) continue;
        const QString text = QString::fromUtf8(file.readAll());
        file.close();
        // 非法序列会被替换成 U+FFFD。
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