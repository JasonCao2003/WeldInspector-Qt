#include "ui/infer_palette.h"

namespace weld {
namespace {

// Python 里是 sum(ord(c) for c in name)
qsizetype codepointSum(const QString& text) {
    qsizetype sum = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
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

}

const QStringList& defectColors() {
    static const QStringList kColors = {
        QStringLiteral("#f56c6c"), QStringLiteral("#e6a23c"), QStringLiteral("#67c23a"),
        QStringLiteral("#409eff"), QStringLiteral("#b37feb"), QStringLiteral("#36cfc9"),
        QStringLiteral("#9254de"), QStringLiteral("#ff9c6e"),
    };
    return kColors;
}

QString colorForLabel(std::optional<qint64> classId, const QString& className) {
    const int count = paletteSize();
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

}