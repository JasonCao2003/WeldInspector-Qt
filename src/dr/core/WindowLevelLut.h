#pragma once

#include <QImage>

#include <array>

#include "dr/core/ImageData.h"

namespace weld::dr {

class WindowLevelLut {
public:
    static constexpr int kMaxValue = 65535;
    static constexpr int kDefaultLevel = (kMaxValue + 1) / 2;
    static constexpr int kDefaultWidth = kMaxValue;
    static constexpr int kTableSize = 65536;

    // 构造为「16bit 全量程」：W = 65535，L = 32768
    WindowLevelLut();

    // 构造并立即按给定的 W/L 建表
    explicit WindowLevelLut(int windowWidth, int windowLevel);

    // 按新 W/L 重建查找表
    void rebuild(int windowWidth, int windowLevel);

    // 回到默认 W/L（构造时给的，或 setDefaultFromImage 之后定的）
    void reset();

    int windowWidth() const { return windowWidth_; }
    int windowLevel() const { return windowLevel_; }

    void setInverted(bool inverted);
    bool isInverted() const { return inverted_; }

    // 从影像直方图的 2%~98% 分位定出默认 W/L（Prompt §5.1）
    void setDefaultFromImage(const ImageData& image);

    // 直接指定默认 W/L（DICOM (0028,1050)/(0028,1051) 初始化用）
    void setDefault(int windowWidth, int windowLevel);

    int defaultWindowWidth() const { return defaultWindowWidth_; }
    int defaultWindowLevel() const { return defaultWindowLevel_; }

    // 相对调整窗宽（增加对比度 = ×0.9，W 下限 1；降低对比度 = ×1.1，上限 65535）
    bool adjustWidth(double factor);

    // 相对调整窗位（增加亮度 = +W×0.05，上限 65535）
    bool adjustLevel(double delta);

    // 单点查表（px 域的灰度 → 8bit 显示值）
    quint8 map(quint16 raw) const { return table_[raw]; }

    // 整表引用
    const std::array<quint8, kTableSize>& table() const { return table_; }

    // 把影像映射成 Format_Grayscale8
    QImage apply(const ImageData& image) const;

    // 人类可读的 "W:255 L:128"（截图与状态栏都直接用它）
    QString toDisplayString() const;

private:
    void clampWindow(int& windowWidth, int& windowLevel) const;
    void fill();

    int windowWidth_ = kDefaultWidth;
    int windowLevel_ = kDefaultLevel;
    int defaultWindowWidth_ = kDefaultWidth;
    int defaultWindowLevel_ = kDefaultLevel;
    bool inverted_ = false;
    std::array<quint8, kTableSize> table_{};
};

}