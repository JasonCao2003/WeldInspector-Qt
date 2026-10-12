#include "dr/core/WindowLevelLut.h"

#include <QString>

#include <algorithm>
#include <cmath>

namespace weld::dr {
namespace {

/// 窗宽的合法下限。W=0 会让 (hi - lo) 除零，所以钳到 1（纯黑或纯白）。
constexpr int kMinWindowWidth = 1;

/// round() 而不是截断：截断会让整个低灰度区间少 1 级，肉眼可见的偏暗。
inline quint8 scaleToByte(double ratio) {
    const int value = static_cast<int>(std::lround(ratio * 255.0));
    return quint8(std::min(255, std::max(0, value)));
}

}  // namespace

WindowLevelLut::WindowLevelLut() {
    windowWidth_ = defaultWindowWidth_ = kDefaultWidth;
    windowLevel_ = defaultWindowLevel_ = kDefaultLevel;
    fill();
}

WindowLevelLut::WindowLevelLut(int windowWidth, int windowLevel) {
    windowWidth_ = windowWidth;
    windowLevel_ = windowLevel;
    clampWindow(windowWidth_, windowLevel_);
    defaultWindowWidth_ = windowWidth_;
    defaultWindowLevel_ = windowLevel_;
    fill();
}

void WindowLevelLut::rebuild(int windowWidth, int windowLevel) {
    int width = windowWidth;
    int level = windowLevel;
    clampWindow(width, level);
    if (width == windowWidth_ && level == windowLevel_) return;
    windowWidth_ = width;
    windowLevel_ = level;
    fill();
}

void WindowLevelLut::reset() {
    rebuild(defaultWindowWidth_, defaultWindowLevel_);
}

void WindowLevelLut::setInverted(bool inverted) {
    if (inverted_ == inverted) return;
    inverted_ = inverted;
    // 反相是在「非反相表」上二次映射的，所以整表都要重算。
    fill();
}

void WindowLevelLut::setDefault(int windowWidth, int windowLevel) {
    clampWindow(windowWidth, windowLevel);
    defaultWindowWidth_ = windowWidth;
    defaultWindowLevel_ = windowLevel;
}

void WindowLevelLut::setDefaultFromImage(const ImageData& image) {
    if (image.isNull()) return;

    const quint16 low = image.percentile(0.02);
    const quint16 high = image.percentile(0.98);
    // 纯色影像（2% 与 98% 分位相同）时分位拉伸会把 W 压成 1，图像全黑。
    // 这种情况退回全量程。
    const int width = (high > low) ? int(high) - int(low) + 1 : kDefaultWidth;
    const int level = (high > low) ? (int(high) + int(low)) / 2 : kDefaultLevel;

    defaultWindowWidth_ = std::min(kMaxValue, width);
    defaultWindowLevel_ = std::min(kMaxValue, std::max(0, level));
}

bool WindowLevelLut::adjustWidth(double factor) {
    if (!(factor > 0.0)) return false;
    int target = std::min(kMaxValue, std::max(kMinWindowWidth, int(std::lround(double(windowWidth_) * factor))));

    // ⚠️ 必须保证「每次调用都有进展」。直接 round 会在某些值上原地踏步：
    //    W=5、×0.9 → round(4.5)=5，W=10、×0.9 → round(9)=9（差 1）、
    //    W=3、×1.1 → round(3.3)=3。于是「连点增加对比度」看起来完全没反应，
    //    而且永远走不到 W 的下限 1 —— 钳位形同虚设。
    if (target == windowWidth_) {
        target = (factor < 1.0) ? windowWidth_ - 1 : windowWidth_ + 1;
        target = std::min(kMaxValue, std::max(kMinWindowWidth, target));
    }
    if (target == windowWidth_) return false;

    rebuild(target, windowLevel_);
    return true;
}

bool WindowLevelLut::adjustLevel(double delta) {
    int target = std::min(kMaxValue, std::max(0, int(std::lround(double(windowLevel_) + delta))));

    // 同 adjustWidth：小步长下 round 可能原地不动（delta=0.4、L=1000 → 1000）。
    // 「连点增加亮度」必须每次都有可见进展，否则下限 0 / 上限 65535 走不到。
    if (target == windowLevel_) {
        target = (delta > 0.0) ? windowLevel_ + 1 : windowLevel_ - 1;
        target = std::min(kMaxValue, std::max(0, target));
    }
    if (target == windowLevel_) return false;

    rebuild(windowWidth_, target);
    return true;
}

QImage WindowLevelLut::apply(const ImageData& image) const {
    if (image.isNull()) return {};

    QImage result(image.width(), image.height(), QImage::Format_Grayscale8);
    if (result.isNull()) return {};

    const qsizetype stride = result.bytesPerLine();
    const int width = image.width();
    quint8* destination = result.bits();

    for (int y = 0; y < image.height(); ++y) {
        const quint16* source = image.scanLine(y);
        if (source == nullptr) continue;
        quint8* line = destination + qsizetype(y) * stride;
        for (int x = 0; x < width; ++x) {
            line[x] = table_[source[x]];
        }
        // 清掉行尾对齐填充字节，否则后续格式转换会把它当像素读（噪点）。
        const qsizetype used = qsizetype(width);
        if (stride > used) std::memset(line + used, 0, size_t(stride - used));
    }

    result.setColorCount(256);
    return result;
}

QString WindowLevelLut::toDisplayString() const {
    return QStringLiteral("W:%1 L:%2").arg(windowWidth_).arg(windowLevel_);
}

void WindowLevelLut::clampWindow(int& windowWidth, int& windowLevel) const {
    windowWidth = std::min(kMaxValue, std::max(kMinWindowWidth, windowWidth));
    windowLevel = std::min(kMaxValue, std::max(0, windowLevel));
}

void WindowLevelLut::fill() {
    const double low = double(windowLevel_) - double(windowWidth_) / 2.0;
    const double high = double(windowLevel_) + double(windowWidth_) / 2.0;
    // W 已经被钳到 >=1，但浮点上 high-low 仍可能因舍入变成 0（极端整数位型）。
    const double span = std::max(1.0, high - low);

    if (inverted_) {
        for (int value = 0; value < kTableSize; ++value) {
            quint8 mapped;
            if (double(value) <= low) {
                mapped = 0;
            } else if (double(value) >= high) {
                mapped = 255;
            } else {
                mapped = scaleToByte((double(value) - low) / span);
            }
            table_[value] = quint8(255 - mapped);
        }
        return;
    }

    for (int value = 0; value < kTableSize; ++value) {
        if (double(value) <= low) {
            table_[value] = 0;
        } else if (double(value) >= high) {
            table_[value] = 255;
        } else {
            table_[value] = scaleToByte((double(value) - low) / span);
        }
    }
}

}  // namespace weld::dr