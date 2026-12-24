#pragma once

#include <QColor>
#include <QIcon>

namespace weld::dr {

class IconFactory {
public:
    enum class Glyph {
        kFit,
        kReset,
        kContrastUp,
        kContrastDown,
        kInvert,
        kMirrorHorizontal,
        kRotateCcw,
        kRotateCw,
        kTags,
        kExportImage,
        kPan,
        kDrawBox,
        kRuler,
    };

    // 生成图标
    static QIcon make(Glyph glyph, const QColor& color);

    // 在 24×24 逻辑网格上绘制单个字形（供测试与复用）
    static QPixmap render(Glyph glyph, int size, const QColor& color);
};

}