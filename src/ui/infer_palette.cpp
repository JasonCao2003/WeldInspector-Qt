#include "ui/infer_palette.h"

namespace weld {
namespace {

// Python 里是 sum(ord(c) for c in name)。QChar::unicode() 只给 UTF-16 码元，
// 遇到增补平面字符（emoji 之类）会算成两个码元 —— 这里逐 code point 累加，
// 与 Python 的行为一致。（类别名实际都是 ASCII/中文 BMP，差异不会显现。）
qsizetype codepointSum(const QString& text) {
    qsizetype sum = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        // 代理对：高低两个码元合成一个 code point 再累加，和 Python 的 ord() 对齐。
        if (ch.isHighSurrogate() && i + 1 < text.size() && text.at(i + 1).isLowSurrogate()) {
            sum += QChar::surrogateToUcs4(ch, text.at(i + 1));
            ++i;
            continue;
        }
        sum += ch.unicode();
    }
    return sum;
}

int paletteSize() { return int(defectColors().size()); }

}  // namespace

const QStringList& defectColors() {
    // 与 Web 端 src/utils/defect.js 的 DEFECT_COLORS 逐字一致，改一处要全端同步。
    static const QStringList kColors = {
        QStringLiteral("#f56c6c"), QStringLiteral("#e6a23c"), QStringLiteral("#67c23a"),
        QStringLiteral("#409eff"), QStringLiteral("#b37feb"), QStringLiteral("#36cfc9"),
        QStringLiteral("#9254de"), QStringLiteral("#ff9c6e"),
    };
    return kColors;
}

QString colorForLabel(std::optional<qint64> classId, const QString& className) {
    const int count = paletteSize();
    // classId 非空且非 0 才用；class_id=0 在库里表示「没分类」，退到名称哈希。
    if (classId.has_value() && *classId != 0) {
        return defectColors().at(int((*classId - 1) % count + count) % count);
    }
    if (className.isEmpty()) {
        return defectColors().at(0);
    }
    return defectColors().at(int(codepointSum(className) % count));
}

QString colorForStatus(std::optional<bool> overLimit) {
    if (!overLimit.has_value()) {
        return QString::fromLatin1(kColorUnknown);
    }
    return QString::fromLatin1(*overLimit ? kColorOverLimit : kColorPass);
}

}  // namespace weld