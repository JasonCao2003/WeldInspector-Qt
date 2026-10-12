// 窗宽窗位 → 8bit 显示查找表。
//
// **本类是 M2「W/L 拖拽 ≥60fps」的全部秘密**：把逐像素的浮点除法换成一次
// 65536 项的查表。之后无论 W/L 怎么变，代价都只是「重算 64KB 表 + 扫一遍
// 像素做查表」，4096×4096 约 15ms，与 W/L 数值无关。
//
// LUT 的构造严格照 DICOM PS3.3 C.11.2.1.2 的线性 VOI 变换：
//
//     lo = wl - ww/2,  hi = wl + ww/2
//     v <= lo → 0        v >= hi → 255
//     否则 round((v - lo) / (hi - lo) * 255)
//
// ⚠️ **反相（正片）在映射之后取 255-out，不改 ImageData。** 这样「负片 ⇄
//    正片」永远可逆，且吸管读到的仍是原始灰度。
//
// ⚠️ 本文件属 core 层：**不得 include <QtWidgets>**。
#pragma once

#include <QImage>

#include <array>

#include "dr/core/ImageData.h"

namespace weld::dr {

/// 65536 项的 8bit 查找表。**非线程安全**：每个线程各持一份。
class WindowLevelLut {
public:
    /// 16bit 值域上限（同时是窗宽的合法上限）。
    static constexpr int kMaxValue = 65535;
    /// 默认窗位。
    ///
    /// ⚠️ **是 32768 而不是 32767。** 65535 / 2 的整数除法得 32767，
    ///    那会把中灰偏暗半级 —— 肉眼在连续灰阶上看得出来，而且与截图里的
    ///    `L:32768` 对不上。正确的中点是 (65535 + 1) / 2。
    static constexpr int kDefaultLevel = (kMaxValue + 1) / 2;
    /// 默认窗宽 = 全量程。
    static constexpr int kDefaultWidth = kMaxValue;
    /// LUT 长度 —— 覆盖整个 16bit 输入域。
    static constexpr int kTableSize = 65536;

    /// 构造为「16bit 全量程」：W = 65535，L = 32768。
    WindowLevelLut();

    /// 构造并立即按给定的 W/L 建表。
    explicit WindowLevelLut(int windowWidth, int windowLevel);

    /// 按新 W/L 重建查找表。参数越界会被钳到合法区间，不抛异常。
    void rebuild(int windowWidth, int windowLevel);

    /// 回到默认 W/L（构造时给的，或 setDefaultFromImage 之后定的）。
    void reset();

    int windowWidth() const { return windowWidth_; }
    int windowLevel() const { return windowLevel_; }

    void setInverted(bool inverted);
    bool isInverted() const { return inverted_; }

    /// 从影像直方图的 2%~98% 分位定出默认 W/L（Prompt §5.1）。
    ///
    /// 评片胶片绝大部分是本底，全量程 W 会让焊缝细节糊成一片；
    /// 分位拉伸才能看清。影像为空时保持全量程不变。
    void setDefaultFromImage(const ImageData& image);

    /// 直接指定默认 W/L（DICOM (0028,1050)/(0028,1051) 初始化用）。
    ///
    /// ⚠️ 只改**默认值**，不改当前档 —— 调用方随后需要 reset() 或
    ///    `rebuild(defaultWindowWidth(), defaultWindowLevel())`。与
    ///    setDefaultFromImage 的区别：那是按直方图算，这是外部给定。
    ///    越界参数会被钳到合法区间。
    void setDefault(int windowWidth, int windowLevel);

    int defaultWindowWidth() const { return defaultWindowWidth_; }
    int defaultWindowLevel() const { return defaultWindowLevel_; }

    /// 相对调整窗宽（增加对比度 = ×0.9，W 下限 1；降低对比度 = ×1.1，上限 65535）。
    /// @return W 真的变了才返回 true。
    bool adjustWidth(double factor);

    /// 相对调整窗位（增加亮度 = +W×0.05，上限 65535）。
    /// @return L 真的变了才返回 true。
    bool adjustLevel(double delta);

    /// 单点查表（px 域的灰度 → 8bit 显示值）。
    quint8 map(quint16 raw) const { return table_[raw]; }

    /// 整表引用。**只读** —— 想改请走 rebuild()。
    const std::array<quint8, kTableSize>& table() const { return table_; }

    /// 把影像映射成 Format_Grayscale8。
    ///
    /// 逐行写入并**清零行尾填充字节**：QImage 要求 scanline 按 4 字节对齐，
    /// 宽度不是 4 的倍数时行尾有 1~3 个填充字节。留着未初始化会让
    /// convertToFormat() 之后出现随机噪点。
    QImage apply(const ImageData& image) const;

    /// 人类可读的 "W:255 L:128"（截图与状态栏都直接用它）。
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

}  // namespace weld::dr