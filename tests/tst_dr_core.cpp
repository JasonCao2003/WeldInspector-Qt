#include <QtTest>

#include <cmath>

#include "dr/core/Densitometer.h"
#include "dr/core/Geometry.h"
#include "dr/core/ImageData.h"
#include "dr/core/PixelSpacing.h"
#include "dr/core/WindowLevelLut.h"

using namespace weld::dr;

namespace {

// 构造一张内容确定的测试影像：值 = (x*7 + y*13) % 65536
ImageData makeRamp(int width, int height) {
    ImageData image = ImageData::create(width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            image.setValueAt(x, y, quint16((x * 7 + y * 13) % 65536));
        }
    }
    return image;
}

// 断言两个 double 在 eps 内相等
void nearlyEqual(double actual, double expected, double eps, const char* context) {
    if (std::abs(actual - expected) > eps) {
        QFAIL(qPrintable(QStringLiteral("%1: 期望 %2，实际 %3")
                             .arg(QString::fromLatin1(context))
                             .arg(expected)
                             .arg(actual)));
    }
}

}

class DrCoreTest : public QObject {
    Q_OBJECT

private slots:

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


    void imageDataPercentileAndExtremes();
    void imageDataHistogramInvalidatedBySpacing();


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
    QCOMPARE(int(lut.map(0)), 0);
    QCOMPARE(int(lut.map(65535)), 255);
    QCOMPARE(int(lut.map(32768)), 128);
}

void DrCoreTest::lutClampsBelowAndAboveWindow() {
    WindowLevelLut lut(255, 128);
    const double low = 128 - 255 / 2.0;
    const double high = 128 + 255 / 2.0;
    QCOMPARE(int(lut.map(0)), 0);

    QCOMPARE(int(lut.map(quint16(std::ceil(low)))), 1);
    QCOMPARE(int(lut.map(0)), 0);
    QCOMPARE(int(lut.map(256)), 255);
    QCOMPARE(int(lut.map(255)), 255);
    QCOMPARE(int(lut.map(254)), 254);

    Q_UNUSED(high)
}

void DrCoreTest::lutRebuildClampsInvalidWindowWidth() {
    WindowLevelLut lut;
    lut.rebuild(0, 100);
    QCOMPARE(lut.windowWidth(), 1);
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

    QCOMPARE(int(image.valueAt(0, 0)), int(before));
    QVERIFY(image.valueAt(0, 0) > 255);
}

void DrCoreTest::lutDefaultFromImageUsesPercentiles() {
    ImageData ramp = makeRamp(256, 256);

    WindowLevelLut lut;
    lut.setDefaultFromImage(ramp);
    QVERIFY(lut.defaultWindowWidth() > 0);
    QVERIFY(lut.defaultWindowWidth() < 65535);

    const quint16 low = ramp.percentile(0.02);
    const quint16 high = ramp.percentile(0.98);
    QVERIFY2(low < high, "2% 分位必须小于 98% 分位");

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

    for (int i = 0; i < 200; ++i) lut.adjustWidth(0.9);
    QCOMPARE(lut.windowWidth(), 1);
    QVERIFY(!lut.adjustWidth(0.9));

    WindowLevelLut wide(60000, 100);
    for (int i = 0; i < 20; ++i) wide.adjustWidth(1.1);
    QCOMPARE(wide.windowWidth(), 65535);

    WindowLevelLut level(100, 0);
    QVERIFY(!level.adjustLevel(-1.0));
    level.adjustLevel(50);
    QCOMPARE(level.windowLevel(), 50);
}

void DrCoreTest::lutApplyProducesAlignedScanlines() {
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

    QCOMPARE(result.bytesPerLine() % 4, 0);

    for (int y = 0; y < 3; ++y) {
        const uchar* line = result.constScanLine(y);
        for (int x = 0; x < 5; ++x) {
            QCOMPARE(int(line[x]), int(lut.map(quint16(y * 5 + x))));
        }
    }

    QVERIFY(lut.apply(ImageData()).isNull());
}

void DrCoreTest::lutResetRestoresDefaults() {
    WindowLevelLut lut(1000, 5000);
    lut.setInverted(true);
    lut.rebuild(200, 200);
    lut.reset();
    QCOMPARE(lut.windowWidth(), 1000);
    QCOMPARE(lut.windowLevel(), 5000);
    QVERIFY(lut.isInverted());
}

void DrCoreTest::lutSetDefaultIsResettable() {
    WindowLevelLut lut;
    lut.setDefault(4096, 2048);
    lut.rebuild(lut.defaultWindowWidth(), lut.defaultWindowLevel());
    QCOMPARE(lut.windowWidth(), 4096);
    QCOMPARE(lut.windowLevel(), 2048);
    QCOMPARE(lut.defaultWindowWidth(), 4096);

    lut.rebuild(1000, 500);
    lut.reset();
    QCOMPARE(lut.windowWidth(), 4096);
    QCOMPARE(lut.windowLevel(), 2048);

    lut.setDefault(0, -5);
    QCOMPARE(lut.defaultWindowWidth(), 1);
    QCOMPARE(lut.defaultWindowLevel(), 0);
}


void DrCoreTest::spacingParsesDicomString() {
    const PixelSpacing spacing = PixelSpacing::fromDicomString(QStringLiteral("0.2\\0.2"));
    QVERIFY(spacing.isValid());
    nearlyEqual(spacing.xMillimeters(), 0.2, kEps, "x");
    nearlyEqual(spacing.yMillimeters(), 0.2, kEps, "y");
    QCOMPARE(int(spacing.source()), int(PixelSpacing::Source::kDicomTag));
    QVERIFY(spacing.isCalibrated());

    const PixelSpacing anisotropic = PixelSpacing::fromDicomString(QStringLiteral("0.25\\0.20"));
    nearlyEqual(anisotropic.xMillimeters(), 0.25, kEps, "ax");
    nearlyEqual(anisotropic.yMillimeters(), 0.20, kEps, "ay");

    QVERIFY(!PixelSpacing::fromDicomString(QStringLiteral("abc")).isCalibrated());
    QVERIFY(!PixelSpacing::fromDicomString(QString()).isCalibrated());
    QVERIFY(!PixelSpacing::fromDicomString(QStringLiteral("-1")).isCalibrated());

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
    nearlyEqual(spacing.rawX(), 1.0, kEps, "raw x");

    QVERIFY(!PixelSpacing(1.0, 1.0, QStringLiteral("inch")).isValid());
}

void DrCoreTest::spacingSourceTracking() {
    PixelSpacing spacing;
    QVERIFY(!spacing.isCalibrated());
    QCOMPARE(int(spacing.source()), int(PixelSpacing::Source::kDefault));
    nearlyEqual(spacing.xMillimeters(), 1.0, kEps, "默认 1.0");

    spacing.setManual(0.15, 0.15);
    QVERIFY(spacing.isCalibrated());
    QCOMPARE(int(spacing.source()), int(PixelSpacing::Source::kManual));
    QVERIFY(!pixelSpacingSourceName(PixelSpacing::Source::kManual).isEmpty());
}

void DrCoreTest::spacingFallbackDefaultIsUsable() {
    const PixelSpacing fallback = PixelSpacing::fallbackDefault();
    QVERIFY(fallback.isCalibrated());
    QVERIFY(fallback.isPhysicalValid());
    nearlyEqual(fallback.xMillimeters(), 0.0313, kEps, "fallback x");
    nearlyEqual(fallback.yMillimeters(), 0.0313, kEps, "fallback y");
    QCOMPARE(int(fallback.source()), int(PixelSpacing::Source::kFallback));

    QVERIFY(!pixelSpacingSourceName(PixelSpacing::Source::kFallback).isEmpty());
    QVERIFY(pixelSpacingSourceName(PixelSpacing::Source::kFallback) !=
            pixelSpacingSourceName(PixelSpacing::Source::kDefault));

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

    const PixelSpacing uncalibrated;
    valid = true;
    nearlyEqual(Geometry::lengthMm(a, b, uncalibrated, &valid), 5.0, kEps, "未标定退回 px");
    QVERIFY(!valid);

    nearlyEqual(Geometry::lengthMm(a, b, uncalibrated), 5.0, kEps, "无 outValid");
}

void DrCoreTest::geometryLengthWithAnisotropicSpacing() {
    const PixelSpacing spacing(0.25, 0.20);
    bool valid = false;

    nearlyEqual(Geometry::lengthMm(QPointF(0, 0), QPointF(4, 0), spacing, &valid), 1.0, kEps,
                "纯 X");
    QVERIFY(valid);

    nearlyEqual(Geometry::lengthMm(QPointF(0, 0), QPointF(0, 5), spacing, &valid), 1.0, kEps,
                "纯 Y");
    QVERIFY(valid);

    nearlyEqual(Geometry::lengthMm(QPointF(0, 0), QPointF(3, 4), spacing, &valid),
                std::sqrt(1.2025), 1e-9, "斜线");

    QVERIFY(std::abs(Geometry::lengthMm(QPointF(0, 0), QPointF(3, 4), spacing) - 1.25) > 1e-6);
}

void DrCoreTest::geometryAreaAndCircle() {
    const PixelSpacing spacing(0.2, 0.2);
    bool valid = false;

    nearlyEqual(Geometry::areaMm2(QSizeF(100, 50), spacing, &valid), 200.0, 1e-9, "面积");
    QVERIFY(valid);

    nearlyEqual(Geometry::circleAreaMm2(5.0, spacing), M_PI * 25.0 * 0.04, 1e-9, "圆面积");

    nearlyEqual(Geometry::areaMm2(QSizeF(-100, 50), spacing), 200.0, 1e-9, "负宽高");

    nearlyEqual(Geometry::areaMm2(QSizeF(100, 50), PixelSpacing(), &valid), 0.0, kEps,
                "未标定面积");
    QVERIFY(!valid);
}

void DrCoreTest::geometryRotatedSize() {
    QCOMPARE(Geometry::rotatedSize(100, 50, 0), QSize(100, 50));
    QCOMPARE(Geometry::rotatedSize(100, 50, 1), QSize(50, 100));
    QCOMPARE(Geometry::rotatedSize(100, 50, 2), QSize(100, 50));
    QCOMPARE(Geometry::rotatedSize(100, 50, 3), QSize(50, 100));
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

    const double steps[] = {0.5, 1.0, 2.0, 4.0, 8.0};
    for (double scale : steps) {
        const double step = Geometry::rulerStepMm(scale, spacing);
        QVERIFY2(step > 0.0, "刻度必须为正");
        const double mantissa = step / std::pow(10.0, std::floor(std::log10(step)));
        const bool nice = std::abs(mantissa - 1.0) < 1e-6 || std::abs(mantissa - 2.0) < 1e-6 ||
                          std::abs(mantissa - 5.0) < 1e-6 || std::abs(mantissa - 10.0) < 1e-6;
        QVERIFY2(nice, qPrintable(QStringLiteral("scale=%1 步长=%2 不是整数档").arg(scale).arg(step)));
    }

    QVERIFY(Geometry::rulerStepMm(8.0, spacing) <= Geometry::rulerStepMm(0.5, spacing));

    nearlyEqual(Geometry::rulerStepMm(0.0, spacing), 1.0, kEps, "scale=0");
    nearlyEqual(Geometry::rulerStepMm(1.0, PixelSpacing()), 1.0, kEps, "未标定");
}

void DrCoreTest::geometryNormalizedRect() {
    const QRectF a = Geometry::normalized(QPointF(10, 20), QPointF(5, 8));
    nearlyEqual(a.left(), 5.0, kEps, "left");
    nearlyEqual(a.top(), 8.0, kEps, "top");
    nearlyEqual(a.width(), 5.0, kEps, "width");
    nearlyEqual(a.height(), 12.0, kEps, "height");

    const QRectF b = Geometry::normalized(QPointF(10, 20), QPointF(30, 40));
    nearlyEqual(b.left(), 10.0, kEps, "正向 left");
    nearlyEqual(b.width(), 20.0, kEps, "正向 width");

    const QPointF image(123.0, 456.0);
    const QPointF view = Geometry::imageToView(image, 2.5, QPointF(10, -20));
    const QPointF back = Geometry::viewToImage(view, 2.5, QPointF(10, -20));
    nearlyEqual(back.x(), image.x(), 1e-9, "视图往返 x");
    nearlyEqual(back.y(), image.y(), 1e-9, "视图往返 y");

    QVERIFY(Geometry::viewToImage(QPointF(1, 1), 0.0).isNull());
}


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

    QCOMPARE(int(ramp.valueAt(-1, 0)), 0);
    QCOMPARE(int(ramp.valueAt(0, -1)), 0);
    QCOMPARE(int(ramp.valueAt(1000, 1000)), 0);
    QCOMPARE(ramp.scanLine(9999), nullptr);

    const ImageData empty;
    QCOMPARE(int(empty.percentile(0.5)), 0);
    QCOMPARE(empty.rect(), QRect());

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
    QCOMPARE(int(ramp.percentile(0.5)), int(before));
    QCOMPARE(ramp.spacing().source(), PixelSpacing::Source::kManual);

    ramp.setSpacing(ramp.spacing());
    QCOMPARE(int(ramp.percentile(0.5)), int(before));

    quint16 buffer[4] = {1, 2, 3, 4};
    ImageData fromRaw = ImageData::fromRaw(2, 2, buffer);
    QCOMPARE(int(fromRaw.valueAt(0, 0)), 1);
    QCOMPARE(int(fromRaw.valueAt(1, 1)), 4);
    buffer[0] = 999;
    QCOMPARE(int(fromRaw.valueAt(0, 0)), 1);
}


void DrCoreTest::densitometerNeedsCalibration() {
    Densitometer densitometer;
    QVERIFY(!densitometer.isCalibrated());
    QVERIFY(std::isnan(densitometer.measure(30000)));

    ImageData ramp = makeRamp(16, 16);
    densitometer.calibrateFromImage(ramp);
    QVERIFY(densitometer.isCalibrated());
    QVERIFY(densitometer.isRelative());
    QCOMPARE(densitometer.referenceSource(), Densitometer::ReferenceSource::kImageMax);
    QVERIFY2(!std::isnan(densitometer.measure(30000)),
             "降级基准下也必须能读出黑度，只是它是相对值");

    densitometer.setReferenceGray(65535.0);
    QVERIFY(densitometer.isCalibrated());
    QVERIFY(!densitometer.isRelative());
    QCOMPARE(densitometer.referenceSource(), Densitometer::ReferenceSource::kPunched);
    nearlyEqual(densitometer.referenceGray(), 65535.0, kEps, "基准");

    ImageData black = ImageData::create(16, 16);
    Densitometer blank;
    blank.calibrateFromImage(black);
    QVERIFY(!blank.isCalibrated());
    QCOMPARE(blank.referenceSource(), Densitometer::ReferenceSource::kNone);

    densitometer.setReferenceGray(-1.0);
    QVERIFY(!densitometer.isCalibrated());
    densitometer.setReferenceGray(0.0);
    QVERIFY(!densitometer.isCalibrated());
}

void DrCoreTest::densitometerSinglePoint() {
    Densitometer densitometer;
    densitometer.setReferenceGray(10000.0);

    nearlyEqual(densitometer.measure(10000), 0.0, 1e-9, "D=0");
    nearlyEqual(densitometer.measure(1000), 1.0, 1e-9, "D=1");
    nearlyEqual(densitometer.measure(100), 2.0, 1e-9, "D=2");

    QVERIFY(std::isnan(densitometer.measure(0)));
}

void DrCoreTest::densitometerRegionStatistics() {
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

    const QString summary = Densitometer::describe(stats);
    QVERIFY(summary.contains(QStringLiteral("均值")));
    QVERIFY(summary.contains(QStringLiteral("标准差")));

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

    const Densitometer::Statistics stats = densitometer.measureRegion(image, QRect(-2, -2, 100, 100));
    QCOMPARE(stats.count, quint64(16));
    nearlyEqual(stats.mean, 0.0, 1e-9, "裁剪后平均");

    QCOMPARE(densitometer.measureRegion(ImageData(), QRect(0, 0, 4, 4)).count, quint64(0));

    Densitometer uncalibrated;
    QCOMPARE(uncalibrated.measureRegion(image, QRect(0, 0, 4, 4)).count, quint64(0));
}

QTEST_MAIN(DrCoreTest)
#include "tst_dr_core.moc"