// DR 评片子系统 core 层单测（Prompt §八要求覆盖：序列化 / LUT / 几何换算）。
//
// 这里覆盖 **M1 已有** 的三块：WindowLevelLut / Geometry(+PixelSpacing) /
// Densitometer(+ImageData)。序列化（Shape ↔ JSON）在 M5 落地后补。
//
// ⚠️ 必须离屏运行（tests/CMakeLists.txt 已设 QT_QPA_PLATFORM=offscreen）：
//    本文件链接 weldgui → Qt6::Gui，QTEST_MAIN 建的是 QGuiApplication。
#include <QtTest>

#include <cmath>

#include "dr/core/Densitometer.h"
#include "dr/core/Geometry.h"
#include "dr/core/ImageData.h"
#include "dr/core/PixelSpacing.h"
#include "dr/core/WindowLevelLut.h"

using namespace weld::dr;

namespace {

/// 构造一张内容确定的测试影像：值 = (x*7 + y*13) % 65536。
ImageData makeRamp(int width, int height) {
    ImageData image = ImageData::create(width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            image.setValueAt(x, y, quint16((x * 7 + y * 13) % 65536));
        }
    }
    return image;
}

/// 断言两个 double 在 eps 内相等。
void nearlyEqual(double actual, double expected, double eps, const char* context) {
    if (std::abs(actual - expected) > eps) {
        QFAIL(qPrintable(QStringLiteral("%1: 期望 %2，实际 %3")
                             .arg(QString::fromLatin1(context))
                             .arg(expected)
                             .arg(actual)));
    }
}

}  // namespace

class DrCoreTest : public QObject {
    Q_OBJECT

private slots:
    // -- WindowLevelLut -----------------------------------------------------

    void lutDefaultsToFullRange();
    void lutClampsBelowAndAboveWindow();
    void lutRebuildClampsInvalidWindowWidth();
    void lutInvertIsExactComplement();
    void lutInvertDoesNotTouchImageData();
    void lutDefaultFromImageUsesPercentiles();
    void lutAdjustWidthAndLevel();
    void lutApplyProducesAlignedScanlines();
    void lutResetRestoresDefaults();
    void lutSetDefaultIsResettable();

    // -- Geometry / PixelSpacing ------------------------------------------

    void spacingParsesDicomString();
    void spacingConvertsCentimeters();
    void spacingSourceTracking();
    void spacingFallbackDefaultIsUsable();
    void geometryLengthPixelAndMillimeter();
    void geometryLengthWithAnisotropicSpacing();
    void geometryAreaAndCircle();
    void geometryRotatedSize();
    void geometryRotateQuarterIsInvertible();
    void geometryMirrorIsInvolutive();
    void geometryRulerStepIsNiceNumber();
    void geometryNormalizedRect();

    // -- ImageData ---------------------------------------------------------

    void imageDataPercentileAndExtremes();
    void imageDataHistogramInvalidatedBySpacing();

    // -- Densitometer ------------------------------------------------------

    void densitometerNeedsCalibration();
    void densitometerSinglePoint();
    void densitometerRegionStatistics();
    void densitometerRegionClipsOutOfBounds();

private:
    static constexpr double kEps = 1e-9;
};

void DrCoreTest::lutDefaultsToFullRange() {
    WindowLevelLut lut;
    QCOMPARE(lut.windowWidth(), 65535);
    QCOMPARE(lut.windowLevel(), 32768);
    // 全量程下最小值→0，最大值→255。
    QCOMPARE(int(lut.map(0)), 0);
    QCOMPARE(int(lut.map(65535)), 255);
    QCOMPARE(int(lut.map(32768)), 128);
}

void DrCoreTest::lutClampsBelowAndAboveWindow() {
    // W=255, L=128 —— 与截图里的读数一致。
    WindowLevelLut lut(255, 128);
    const double low = 128 - 255 / 2.0;  ///< = 0.5
    const double high = 128 + 255 / 2.0;  ///< = 255.5
    QCOMPARE(int(lut.map(0)), 0);         ///< 0 < lo → 钳到 0

    // ⚠️ lo = 0.5 不是整数，所以「恰好落在 lo 上」不存在。真正要验的是
    //    边界判定用 <=：lo 向上取整得 1，1 > lo 属于窗内 → 应为 1 而不是 0。
    //    （早先写成 lround(lo)==0 是错的：lround(0.5)=1。）
    QCOMPARE(int(lut.map(quint16(std::ceil(low)))), 1);
    // lo 之下 → 0。
    QCOMPARE(int(lut.map(0)), 0);
    // 落在 hi 之上 → 255（>= 判断）。hi = 255.5，故 256 与 255 都在窗外。
    QCOMPARE(int(lut.map(256)), 255);
    QCOMPARE(int(lut.map(255)), 255);
    // hi 之下的最大值 254：(254 - 0.5) / 255 = 0.9941 → ×255 = 253.5 → 254
    QCOMPARE(int(lut.map(254)), 254);

    Q_UNUSED(high)
}

void DrCoreTest::lutRebuildClampsInvalidWindowWidth() {
    WindowLevelLut lut;
    // W=0 会让 (hi - lo) 除零 → 必须被钳到 1。
    lut.rebuild(0, 100);
    QCOMPARE(lut.windowWidth(), 1);
    // W 负数、越界 16bit 也要钳。
    lut.rebuild(-50, 999999);
    QCOMPARE(lut.windowWidth(), 1);
    QCOMPARE(lut.windowLevel(), 65535);
    lut.rebuild(999999, -1);
    QCOMPARE(lut.windowWidth(), 65535);
    QCOMPARE(lut.windowLevel(), 0);
}

void DrCoreTest::lutInvertIsExactComplement() {
    WindowLevelLut lut(55535, 32768);
    for (int value = 0; value <= 65535; value += 257) {
        const quint8 normal = lut.map(quint16(value));
        lut.setInverted(true);
        QCOMPARE(int(lut.map(quint16(value))), 255 - normal);
        lut.setInverted(false);
        QCOMPARE(int(lut.map(quint16(value))), normal);
    }
}

void DrCoreTest::lutInvertDoesNotTouchImageData() {
    ImageData image = ImageData::create(4, 4);
    image.setValueAt(0, 0, 12345);
    const quint16 before = image.valueAt(0, 0);

    WindowLevelLut lut;
    lut.setInverted(true);
    QImage mapped = lut.apply(image);
    QVERIFY(!mapped.isNull());

    // ⚠️ 核心断言：原始灰度一个字节都不能变。
    QCOMPARE(int(image.valueAt(0, 0)), int(before));
    // 16bit 原值不能被 8bit 显示值污染。
    QVERIFY(image.valueAt(0, 0) > 255);
}

void DrCoreTest::lutDefaultFromImageUsesPercentiles() {
    // 全 0 ~ 全 65535 的斜坡：2% 分位与 98% 分位应接近两端，
    // 默认 W 应明显小于全量程（否则低对比度细节全糊）。
    ImageData ramp = makeRamp(256, 256);

    WindowLevelLut lut;
    lut.setDefaultFromImage(ramp);
    QVERIFY(lut.defaultWindowWidth() > 0);
    QVERIFY(lut.defaultWindowWidth() < 65535);

    // 2% 分位应远小于 98% 分位。
    const quint16 low = ramp.percentile(0.02);
    const quint16 high = ramp.percentile(0.98);
    QVERIFY2(low < high, "2% 分位必须小于 98% 分位");

    // 纯色影像必须退回全量程，否则 W 会被压成 1 → 全黑。
    ImageData flat = ImageData::create(16, 16);
    for (int i = 0; i < 256; ++i) flat.setValueAt(i % 16, i / 16, 30000);
    WindowLevelLut flatLut;
    flatLut.setDefaultFromImage(flat);
    QCOMPARE(flatLut.defaultWindowWidth(), 65535);
    QCOMPARE(flatLut.defaultWindowLevel(), 32768);
}

void DrCoreTest::lutAdjustWidthAndLevel() {
    WindowLevelLut lut(1000, 5000);
    QVERIFY(lut.adjustWidth(0.9));
    QCOMPARE(lut.windowWidth(), 900);
    QVERIFY(lut.adjustWidth(1.1));
    QCOMPARE(lut.windowWidth(), 990);

    // W 下限 1：×0.9 反复调用后必须停在 1，且不再返回 true。
    for (int i = 0; i < 200; ++i) lut.adjustWidth(0.9);
    QCOMPARE(lut.windowWidth(), 1);
    QVERIFY(!lut.adjustWidth(0.9));

    // W 上限 65535。
    WindowLevelLut wide(60000, 100);
    for (int i = 0; i < 20; ++i) wide.adjustWidth(1.1);
    QCOMPARE(wide.windowWidth(), 65535);

    // L 越界钳位。
    WindowLevelLut level(100, 0);
    QVERIFY(!level.adjustLevel(-1.0));  ///< 已在下限
    level.adjustLevel(50);
    QCOMPARE(level.windowLevel(), 50);
}

void DrCoreTest::lutApplyProducesAlignedScanlines() {
    // 宽度刻意取 5（不是 4 的倍数）→ QImage 会加行尾填充字节。
    ImageData image = ImageData::create(5, 3);
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 5; ++x) image.setValueAt(x, y, quint16(y * 5 + x));
    }

    WindowLevelLut lut(65535, 32768);
    const QImage result = lut.apply(image);
    QVERIFY(!result.isNull());
    QCOMPARE(result.width(), 5);
    QCOMPARE(result.height(), 3);
    QCOMPARE(result.format(), QImage::Format_Grayscale8);

    // scanline 必须 4 字节对齐（QImage 的硬性要求）。
    QCOMPARE(result.bytesPerLine() % 4, 0);

    // 逐像素核对映射结果。
    for (int y = 0; y < 3; ++y) {
        const uchar* line = result.constScanLine(y);
        for (int x = 0; x < 5; ++x) {
            QCOMPARE(int(line[x]), int(lut.map(quint16(y * 5 + x))));
        }
    }

    // 空影像必须返回空 QImage（而不是 0×0 的有效图）。
    QVERIFY(lut.apply(ImageData()).isNull());
}

void DrCoreTest::lutResetRestoresDefaults() {
    WindowLevelLut lut(1000, 5000);
    lut.setInverted(true);
    lut.rebuild(200, 200);
    lut.reset();
    QCOMPARE(lut.windowWidth(), 1000);
    QCOMPARE(lut.windowLevel(), 5000);
    // ⚠️ reset() **不**动反相 —— 「还原」是还原 W/L，反相由工具栏单独控制。
    QVERIFY(lut.isInverted());
}

void DrCoreTest::lutSetDefaultIsResettable() {
    // DICOM 窗宽窗位初始化：setDefault 定下「默认」这一档，之后「恢复原图」
    // 必须回到它，而不是直方图/全量程。
    WindowLevelLut lut;
    lut.setDefault(4096, 2048);  ///< 模拟 (0028,1051)/(0028,1050)
    lut.rebuild(lut.defaultWindowWidth(), lut.defaultWindowLevel());
    QCOMPARE(lut.windowWidth(), 4096);
    QCOMPARE(lut.windowLevel(), 2048);
    QCOMPARE(lut.defaultWindowWidth(), 4096);

    // 用户改过 W/L 之后 reset() 回到 DICOM 那一档。
    lut.rebuild(1000, 500);
    lut.reset();
    QCOMPARE(lut.windowWidth(), 4096);
    QCOMPARE(lut.windowLevel(), 2048);

    // 越界参数被钳到合法区间，不抛异常。
    lut.setDefault(0, -5);
    QCOMPARE(lut.defaultWindowWidth(), 1);  ///< W 下限
    QCOMPARE(lut.defaultWindowLevel(), 0);
}

// -- Geometry / PixelSpacing -------------------------------------------------

void DrCoreTest::spacingParsesDicomString() {
    const PixelSpacing spacing = PixelSpacing::fromDicomString(QStringLiteral("0.2\\0.2"));
    QVERIFY(spacing.isValid());
    nearlyEqual(spacing.xMillimeters(), 0.2, kEps, "x");
    nearlyEqual(spacing.yMillimeters(), 0.2, kEps, "y");
    QCOMPARE(int(spacing.source()), int(PixelSpacing::Source::kDicomTag));
    QVERIFY(spacing.isCalibrated());

    // 非等比：两个值不同则原样保留。
    const PixelSpacing anisotropic = PixelSpacing::fromDicomString(QStringLiteral("0.25\\0.20"));
    nearlyEqual(anisotropic.xMillimeters(), 0.25, kEps, "ax");
    nearlyEqual(anisotropic.yMillimeters(), 0.20, kEps, "ay");

    // 非法输入退回默认。
    QVERIFY(!PixelSpacing::fromDicomString(QStringLiteral("abc")).isCalibrated());
    QVERIFY(!PixelSpacing::fromDicomString(QString()).isCalibrated());
    QVERIFY(!PixelSpacing::fromDicomString(QStringLiteral("-1")).isCalibrated());

    // 解码端清洗后的 " / " 形式也必须认（否则真 DICOM 的间距永远读不出）。
    const PixelSpacing cleaned = PixelSpacing::fromDicomString(QStringLiteral("0.0313 / 0.0313"));
    QVERIFY(cleaned.isCalibrated());
    QCOMPARE(int(cleaned.source()), int(PixelSpacing::Source::kDicomTag));
    nearlyEqual(cleaned.xMillimeters(), 0.0313, kEps, "cleaned x");
}

void DrCoreTest::spacingConvertsCentimeters() {
    PixelSpacing spacing(1.0, 1.5, QStringLiteral("cm"));
    QVERIFY(spacing.isValid());
    nearlyEqual(spacing.xMillimeters(), 10.0, kEps, "cm->mm x");
    nearlyEqual(spacing.yMillimeters(), 15.0, kEps, "cm->mm y");
    // 原始记录值不变（供重新编辑）。
    nearlyEqual(spacing.rawX(), 1.0, kEps, "raw x");

    // 未支持单位 → isValid() 必须是 false（而不是默默按 mm 算）。
    QVERIFY(!PixelSpacing(1.0, 1.0, QStringLiteral("inch")).isValid());
}

void DrCoreTest::spacingSourceTracking() {
    PixelSpacing spacing;  ///< 默认
    QVERIFY(!spacing.isCalibrated());
    QCOMPARE(int(spacing.source()), int(PixelSpacing::Source::kDefault));
    nearlyEqual(spacing.xMillimeters(), 1.0, kEps, "默认 1.0");

    spacing.setManual(0.15, 0.15);
    QVERIFY(spacing.isCalibrated());
    QCOMPARE(int(spacing.source()), int(PixelSpacing::Source::kManual));
    QVERIFY(!pixelSpacingSourceName(PixelSpacing::Source::kManual).isEmpty());
}

void DrCoreTest::spacingFallbackDefaultIsUsable() {
    // 影像既无 DICOM 间距、又无人工标定时，复核页用设备缺省 0.0313 兜底 ——
    // 它必须**可用于物理换算**，否则刻度尺只会显示 px。
    const PixelSpacing fallback = PixelSpacing::fallbackDefault();
    QVERIFY(fallback.isCalibrated());
    QVERIFY(fallback.isPhysicalValid());
    nearlyEqual(fallback.xMillimeters(), 0.0313, kEps, "fallback x");
    nearlyEqual(fallback.yMillimeters(), 0.0313, kEps, "fallback y");
    QCOMPARE(int(fallback.source()), int(PixelSpacing::Source::kFallback));

    // 来源名称要能区分「设备缺省」与「未标定」，两种都不是空串。
    QVERIFY(!pixelSpacingSourceName(PixelSpacing::Source::kFallback).isEmpty());
    QVERIFY(pixelSpacingSourceName(PixelSpacing::Source::kFallback) !=
            pixelSpacingSourceName(PixelSpacing::Source::kDefault));

    // 与「未标定」占位值（1.0）不是一回事：默认构造仍未标定。
    QVERIFY(!PixelSpacing().isCalibrated());
}

void DrCoreTest::geometryLengthPixelAndMillimeter() {
    const QPointF a(0, 0);
    const QPointF b(3, 4);
    nearlyEqual(Geometry::lengthPx(a, b), 5.0, kEps, "像素距离");

    const PixelSpacing spacing(0.2, 0.2, QStringLiteral("mm"));
    bool valid = false;
    nearlyEqual(Geometry::lengthMm(a, b, spacing, &valid), 1.0, kEps, "等比 5px*0.2=1mm");
    QVERIFY(valid);

    // 未标定时退回像素距离，但 valid=false（UI 才能提示「间距未标定」）。
    const PixelSpacing uncalibrated;
    valid = true;
    nearlyEqual(Geometry::lengthMm(a, b, uncalibrated, &valid), 5.0, kEps, "未标定退回 px");
    QVERIFY(!valid);

    // ⚠️ 不传 outValid 也不能崩。
    nearlyEqual(Geometry::lengthMm(a, b, uncalibrated), 5.0, kEps, "无 outValid");
}

void DrCoreTest::geometryLengthWithAnisotropicSpacing() {
    // 非等比间距：斜线长度**必须**分别折算，不能用平均间距。
    const PixelSpacing spacing(0.25, 0.20);
    bool valid = false;

    // 沿 X 走 4px → 4 * 0.25 = 1.0mm
    nearlyEqual(Geometry::lengthMm(QPointF(0, 0), QPointF(4, 0), spacing, &valid), 1.0, kEps,
                "纯 X");
    QVERIFY(valid);

    // 沿 Y 走 5px → 5 * 0.20 = 1.0mm
    nearlyEqual(Geometry::lengthMm(QPointF(0, 0), QPointF(0, 5), spacing, &valid), 1.0, kEps,
                "纯 Y");
    QVERIFY(valid);

    // 斜线 3:4 → dx=0.75mm, dy=0.8mm → sqrt(0.5625 + 0.64) = sqrt(1.2025)
    nearlyEqual(Geometry::lengthMm(QPointF(0, 0), QPointF(3, 4), spacing, &valid),
                std::sqrt(1.2025), 1e-9, "斜线");

    // ⚠️ 反例断言：若错误地用「等方间距 = 0.25」算，斜线会得到 1.25mm。
    //    这里锁定正确行为，防止后来者图省事改成单一间距。
    QVERIFY(std::abs(Geometry::lengthMm(QPointF(0, 0), QPointF(3, 4), spacing) - 1.25) > 1e-6);
}

void DrCoreTest::geometryAreaAndCircle() {
    const PixelSpacing spacing(0.2, 0.2);
    bool valid = false;

    // 100×50 px → 20mm × 10mm = 200 mm²
    nearlyEqual(Geometry::areaMm2(QSizeF(100, 50), spacing, &valid), 200.0, 1e-9, "面积");
    QVERIFY(valid);

    // 半径 5px 的圆 → π * 25 * 0.04 = π mm²
    nearlyEqual(Geometry::circleAreaMm2(5.0, spacing), M_PI * 25.0 * 0.04, 1e-9, "圆面积");

    // 负尺寸取绝对值（拖框反向拖会得到负宽高）。
    nearlyEqual(Geometry::areaMm2(QSizeF(-100, 50), spacing), 200.0, 1e-9, "负宽高");

    // 未标定 → 面积 0（面积没有「px 面积」这个退路，长度有）。
    nearlyEqual(Geometry::areaMm2(QSizeF(100, 50), PixelSpacing(), &valid), 0.0, kEps,
                "未标定面积");
    QVERIFY(!valid);
}

void DrCoreTest::geometryRotatedSize() {
    QCOMPARE(Geometry::rotatedSize(100, 50, 0), QSize(100, 50));
    QCOMPARE(Geometry::rotatedSize(100, 50, 1), QSize(50, 100));
    QCOMPARE(Geometry::rotatedSize(100, 50, 2), QSize(100, 50));
    QCOMPARE(Geometry::rotatedSize(100, 50, 3), QSize(50, 100));
    // 负值与超过 4 的值都要归一。
    QCOMPARE(Geometry::rotatedSize(100, 50, -1), QSize(50, 100));
    QCOMPARE(Geometry::rotatedSize(100, 50, 5), QSize(50, 100));
    QCOMPARE(Geometry::normalizeQuarterTurns(-90), 3);
    QCOMPARE(Geometry::normalizeQuarterTurns(450), 1);
}

void DrCoreTest::geometryRotateQuarterIsInvertible() {
    const int width = 100;
    const int height = 50;
    const QPointF original(20, 10);

    for (int turns = 0; turns < 4; ++turns) {
        const QPointF rotated = Geometry::rotateQuarter(original, turns, width, height);
        const QPointF back = Geometry::rotateQuarter(rotated, 4 - turns,
                                                      Geometry::rotatedSize(width, height, turns)
                                                          .width(),
                                                      Geometry::rotatedSize(width, height, turns)
                                                          .height());
        nearlyEqual(back.x(), original.x(), 1e-9, "旋转可逆 x");
        nearlyEqual(back.y(), original.y(), 1e-9, "旋转可逆 y");
    }

    // 旋转 90° 后点必须落在新画布内（原宽高已交换）。
    const QPointF rotated = Geometry::rotateQuarter(QPointF(0, 0), 1, width, height);
    nearlyEqual(rotated.x(), double(height), kEps, "原点旋转后 x = 原高");
    nearlyEqual(rotated.y(), 0.0, kEps, "原点旋转后 y");
}

void DrCoreTest::geometryMirrorIsInvolutive() {
    const QPointF p(30, 12);
    const QPointF h1 = Geometry::mirrorHorizontal(p, 100);
    const QPointF h2 = Geometry::mirrorHorizontal(h1, 100);
    nearlyEqual(h2.x(), p.x(), kEps, "水平镜像两次还原");
    nearlyEqual(h2.y(), p.y(), kEps, "水平镜像两次还原 y");

    const QPointF v1 = Geometry::mirrorVertical(p, 50);
    const QPointF v2 = Geometry::mirrorVertical(v1, 50);
    nearlyEqual(v2.y(), p.y(), kEps, "垂直镜像两次还原");
}

void DrCoreTest::geometryRulerStepIsNiceNumber() {
    const PixelSpacing spacing(0.2, 0.2);

    // 不同缩放下刻度必须是 1/2/5×10ⁿ 的「整数档」。
    const double steps[] = {0.5, 1.0, 2.0, 4.0, 8.0};
    for (double scale : steps) {
        const double step = Geometry::rulerStepMm(scale, spacing);
        QVERIFY2(step > 0.0, "刻度必须为正");
        const double mantissa = step / std::pow(10.0, std::floor(std::log10(step)));
        // 允许 1/2/5/10（10 是浮点误差导致的边界）。
        const bool nice = std::abs(mantissa - 1.0) < 1e-6 || std::abs(mantissa - 2.0) < 1e-6 ||
                          std::abs(mantissa - 5.0) < 1e-6 || std::abs(mantissa - 10.0) < 1e-6;
        QVERIFY2(nice, qPrintable(QStringLiteral("scale=%1 步长=%2 不是整数档").arg(scale).arg(step)));
    }

    // 缩放越大（px/mm 越小），刻度应当不变或变小。
    QVERIFY(Geometry::rulerStepMm(8.0, spacing) <= Geometry::rulerStepMm(0.5, spacing));

    // 非法输入退回 1.0，绝不返回 0 或 NaN（否则画标尺会死循环）。
    nearlyEqual(Geometry::rulerStepMm(0.0, spacing), 1.0, kEps, "scale=0");
    nearlyEqual(Geometry::rulerStepMm(1.0, PixelSpacing()), 1.0, kEps, "未标定");
}

void DrCoreTest::geometryNormalizedRect() {
    const QRectF a = Geometry::normalized(QPointF(10, 20), QPointF(5, 8));
    nearlyEqual(a.left(), 5.0, kEps, "left");
    nearlyEqual(a.top(), 8.0, kEps, "top");
    nearlyEqual(a.width(), 5.0, kEps, "width");
    nearlyEqual(a.height(), 12.0, kEps, "height");

    // 正向拖（右下）也要得到相同的矩形。
    const QRectF b = Geometry::normalized(QPointF(10, 20), QPointF(30, 40));
    nearlyEqual(b.left(), 10.0, kEps, "正向 left");
    nearlyEqual(b.width(), 20.0, kEps, "正向 width");

    // 视图 ↔ 图像往返。
    const QPointF image(123.0, 456.0);
    const QPointF view = Geometry::imageToView(image, 2.5, QPointF(10, -20));
    const QPointF back = Geometry::viewToImage(view, 2.5, QPointF(10, -20));
    nearlyEqual(back.x(), image.x(), 1e-9, "视图往返 x");
    nearlyEqual(back.y(), image.y(), 1e-9, "视图往返 y");

    // scale=0 不得除零崩溃。
    QVERIFY(Geometry::viewToImage(QPointF(1, 1), 0.0).isNull());
}

// -- ImageData ---------------------------------------------------------------

void DrCoreTest::imageDataPercentileAndExtremes() {
    QVERIFY(ImageData().isNull());

    ImageData ramp = makeRamp(64, 64);
    QVERIFY(!ramp.isNull());
    QCOMPARE(ramp.width(), 64);
    QCOMPARE(ramp.bitDepth(), 16);
    QCOMPARE(ramp.rect(), QRect(0, 0, 64, 64));
    QCOMPARE(ramp.histogram().size(), 65536);

    QCOMPARE(int(ramp.minValue()), 0);
    QVERIFY(ramp.maxValue() > 0);
    QVERIFY(ramp.percentile(0.0) <= ramp.percentile(0.5));
    QVERIFY(ramp.percentile(0.5) <= ramp.percentile(1.0));

    // 越界读取返回 0 而不崩。
    QCOMPARE(int(ramp.valueAt(-1, 0)), 0);
    QCOMPARE(int(ramp.valueAt(0, -1)), 0);
    QCOMPARE(int(ramp.valueAt(1000, 1000)), 0);
    QCOMPARE(ramp.scanLine(9999), nullptr);

    // 空影像的统计必须是安全的。
    const ImageData empty;
    QCOMPARE(int(empty.percentile(0.5)), 0);
    QCOMPARE(empty.rect(), QRect());

    // clear() 后回到空态。
    ImageData copy = makeRamp(8, 8);
    copy.clear();
    QVERIFY(copy.isNull());
}

void DrCoreTest::imageDataHistogramInvalidatedBySpacing() {
    ImageData ramp = makeRamp(32, 32);
    QVERIFY(!ramp.histogram().isEmpty());

    const quint16 before = ramp.percentile(0.5);
    ramp.setSpacing(PixelSpacing(0.2, 0.2, QStringLiteral("mm"),
                                 PixelSpacing::Source::kManual));
    // 换间距会重建统计（默认 W/L 从直方图推），但像素值不能变。
    QCOMPARE(int(ramp.percentile(0.5)), int(before));
    QCOMPARE(ramp.spacing().source(), PixelSpacing::Source::kManual);

    // 相同间距重复设置不应作废缓存。
    ramp.setSpacing(ramp.spacing());
    QCOMPARE(int(ramp.percentile(0.5)), int(before));

    // fromRaw 必须深拷贝。
    quint16 buffer[4] = {1, 2, 3, 4};
    ImageData fromRaw = ImageData::fromRaw(2, 2, buffer);
    QCOMPARE(int(fromRaw.valueAt(0, 0)), 1);
    QCOMPARE(int(fromRaw.valueAt(1, 1)), 4);
    buffer[0] = 999;
    QCOMPARE(int(fromRaw.valueAt(0, 0)), 1);  ///< 未被外部改动影响
}

// -- Densitometer ------------------------------------------------------------

void DrCoreTest::densitometerNeedsCalibration() {
    Densitometer densitometer;
    QVERIFY(!densitometer.isCalibrated());
    // 未标定必须返回 NaN（0.0 是合法黑度，不能当哨兵用）。
    QVERIFY(std::isnan(densitometer.measure(30000)));

    // 降级策略：拿本图最大值当基准（Prompt §5.2）。能测出**相对黑度**，
    // 但基准不是曝光片上的空曝区，跨图没有可比性 —— 由 isRelative()
    // 表达，UI 必须据此挂「相对值」标签。
    //
    // ⚠️ 早先这里断言「calibrateFromImage 不置已标定」，measure() 一律
    //    返回 NaN。等于把整个降级策略写死成不可用：界面上黑度永远
    //    显示「—」，而用户会以为是自己操作错了。
    ImageData ramp = makeRamp(16, 16);
    densitometer.calibrateFromImage(ramp);
    QVERIFY(densitometer.isCalibrated());
    QVERIFY(densitometer.isRelative());
    QCOMPARE(densitometer.referenceSource(), Densitometer::ReferenceSource::kImageMax);
    QVERIFY2(!std::isnan(densitometer.measure(30000)),
             "降级基准下也必须能读出黑度，只是它是相对值");

    // 人工在空曝区打点 → 绝对黑度，可跨图比。
    densitometer.setReferenceGray(65535.0);
    QVERIFY(densitometer.isCalibrated());
    QVERIFY(!densitometer.isRelative());
    QCOMPARE(densitometer.referenceSource(), Densitometer::ReferenceSource::kPunched);
    nearlyEqual(densitometer.referenceGray(), 65535.0, kEps, "基准");

    // ⚠️ 全黑影像拿不到有效基准：基准 0 会让 log10(0/v) = -inf，
    //    所有读数变 NaN。必须报「无基准」，而不是给一个假基准。
    ImageData black = ImageData::create(16, 16);
    Densitometer blank;
    blank.calibrateFromImage(black);
    QVERIFY(!blank.isCalibrated());
    QCOMPARE(blank.referenceSource(), Densitometer::ReferenceSource::kNone);

    // 非法基准必须被拒绝。
    densitometer.setReferenceGray(-1.0);
    QVERIFY(!densitometer.isCalibrated());
    densitometer.setReferenceGray(0.0);
    QVERIFY(!densitometer.isCalibrated());
}

void DrCoreTest::densitometerSinglePoint() {
    Densitometer densitometer;
    densitometer.setReferenceGray(10000.0);

    // D = log10(I0/I)：I == I0 → D = 0
    nearlyEqual(densitometer.measure(10000), 0.0, 1e-9, "D=0");
    // I = I0/10 → D = 1
    nearlyEqual(densitometer.measure(1000), 1.0, 1e-9, "D=1");
    // I = I0/100 → D = 2
    nearlyEqual(densitometer.measure(100), 2.0, 1e-9, "D=2");

    // 全黑像素 → NaN（log10(∞) 无意义），不能返回 inf。
    QVERIFY(std::isnan(densitometer.measure(0)));
}

void DrCoreTest::densitometerRegionStatistics() {
    // 构造 4×4：灰度分别为 10000(=D0) / 1000(=D1) / 100(=D2) / 316(=D1.5)
    ImageData image = ImageData::create(4, 1);
    image.setValueAt(0, 0, 10000);
    image.setValueAt(1, 0, 1000);
    image.setValueAt(2, 0, 100);
    image.setValueAt(3, 0, 316);

    Densitometer densitometer;
    densitometer.setReferenceGray(10000.0);

    const Densitometer::Statistics stats = densitometer.measureRegion(image, QRect(0, 0, 4, 1));
    QCOMPARE(stats.count, quint64(4));
    nearlyEqual(stats.maximum, 2.0, 1e-6, "最大黑度");
    nearlyEqual(stats.minimum, 0.0, 1e-6, "最小黑度");
    nearlyEqual(stats.mean, (0.0 + 1.0 + 2.0 + std::log10(10000.0 / 316.0)) / 4.0, 1e-6,
                "平均黑度");

    // 摘要必须包含四个统计量与像素数。
    const QString summary = Densitometer::describe(stats);
    QVERIFY(summary.contains(QStringLiteral("均值")));
    QVERIFY(summary.contains(QStringLiteral("标准差")));

    // 空区域 → count=0，且摘要明确说「无有效读数」。
    const Densitometer::Statistics empty =
        densitometer.measureRegion(image, QRect(100, 100, 10, 10));
    QCOMPARE(empty.count, quint64(0));
    QVERIFY(Densitometer::describe(empty).contains(QStringLiteral("无有效读数")));
}

void DrCoreTest::densitometerRegionClipsOutOfBounds() {
    ImageData image = ImageData::create(4, 4);
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) image.setValueAt(x, y, 10000);
    }

    Densitometer densitometer;
    densitometer.setReferenceGray(10000.0);

    // ⚠️ 越界区域会被裁到 4×4；若不裁，Qt 的 QRect(width>0) 语义会让
    //    代码读到负坐标 —— 那是最典型的越界崩溃来源。
    const Densitometer::Statistics stats = densitometer.measureRegion(image, QRect(-2, -2, 100, 100));
    QCOMPARE(stats.count, quint64(16));
    nearlyEqual(stats.mean, 0.0, 1e-9, "裁剪后平均");

    // 空影像必须安全返回 0。
    QCOMPARE(densitometer.measureRegion(ImageData(), QRect(0, 0, 4, 4)).count, quint64(0));

    // ⚠️ 未标定时必须拒绝测量（返回 0），而不是拿「当前图最大值」当基准
    //    悄悄给一个没有物理意义的黑度。
    Densitometer uncalibrated;
    QCOMPARE(uncalibrated.measureRegion(image, QRect(0, 0, 4, 4)).count, quint64(0));
}

QTEST_MAIN(DrCoreTest)
#include "tst_dr_core.moc"