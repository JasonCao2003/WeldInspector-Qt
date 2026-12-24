#include <QtTest>

#include <QActionGroup>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPixmap>
#include <QScrollBar>
#include <QSet>
#include <QTemporaryDir>
#include <QUndoStack>
#include <QWheelEvent>

#include <cmath>

#include "core/dicom_probe.h"
#include "dr/core/Geometry.h"
#include "dr/core/ImageData.h"
#include "dr/io/RawDecoder.h"
#include "dr/model/DefectOverlay.h"
#include "dr/core/PixelSpacing.h"
#include "core/rules.h"
#include "ui/review/DefectEditDialog.h"
#include "ui/review/DefectPanel.h"
#include "dr/ui/IconFactory.h"
#include "dr/ui/ImageCanvas.h"
#include "dr/ui/PropertyPanel.h"
#include "dr/ui/Theme.h"
#include "dr/ui/ToolBarBuilder.h"

using namespace weld::dr;

namespace {

// 造一张带标定间距的斜坡影像
ImageData makeTestImage(int width, int height) {
    ImageData image = ImageData::create(width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            image.setValueAt(x, y, quint16((x * 37 + y * 53) % 65536));
        }
    }
    image.setSpacing(PixelSpacing(0.2, 0.2, QStringLiteral("mm"),
                                  PixelSpacing::Source::kManual));
    return image;
}

}

class DrGuiTest : public QObject {
    Q_OBJECT

private slots:
    // 构建
    void themeInstallsWithoutCrash();

    // 画布
    void emptyCanvasStartsAtFullRange();
    void loadingImageSetsDefaultWindowLevel();
    void defaultWindowLevelFromDicomInitializesReset();
    void decodeRawReadsDicomSpacingAndWindowLevel();
    void decodeRawUsesFallbackSpacingForBitmaps();
    void decodeRawDecodesGb18030Text();
    void decodeRawHandlesNonAsciiPath();
    void fitAndZoomKeepZoomInRange();
    void zoomAnchorKeepsPointUnderMouse();
    void wheelZoomUsesConfiguredStep();
    void wheelGestureMapping();
    void panToolDragsTheView();
    void zoomInSurvivesViewportResize();
    void centerStaysOnImageWhenFitting();
    void coordinateRoundTrip();
    void invertedOnlyChangesLut();
    void rawValueLookupRespectsBounds();

    // 几何变换（旋转 / 镜像）
    void rotateFourTimesReturnsToOriginal();
    void rotateSwapsDimensions();
    void rotateByStepMatchesGeometryHelper();
    void mirrorTwiceIsIdentity();
    void mirrorMirrorsPixels();
    void transformResetsOnNewImage();
    void rotationDoesNotLosePixelValues();

    // 属性面板
    void propertyPanelInsertExternalTab();

    // 缺陷面板
    void defectPanelStandardRoundTrip();
    void defectEditDialogReadsFields();

    // 叠加框与 16bit 抬升
    void overlayRectNormalizesCorners();
    void overlayTransformIsInvertible();
    void overlayTransformFollowsPixelRotation();
    void overlayColorsAndLineWidth();
    void overlayBoundingHasNoLabelArea();
    void canvasHitTestPrefersTopmost();
    void canvasOverlaySelectionClamps();
    void canvasRotationMovesOverlayWithPixels();
    void hiddenOverlayIsNotHitOrEditable();
    void overlayKeyboardActions();
    void undoRedoKeySignals();
    void measurementsAreUndoable();

    // 16bit 抬升
    void fromQImageScalesEightBitBy257();
    void fromQImageKeepsSixteenBitExact();
    void lossyImageIsMarkedSoMeasurementCanBeBlocked();

    // 图上测距（直尺）
    void measureToolAddsLineBetweenTwoClicks();
    void measureToolEscCancelsInProgress();
    void measureToolRightClickClears();
    void measurementsClearOnImageChange();

    // 叠加框的拖动与缩放
    void hoveringOverlayReportsMoveCursor();
    void cornersReportResizeCursors();
    void draggingBodyMovesTheWholeBox();
    void draggingCornerResizesKeepingOppositeCorner();
    void draggingEdgeResizesOnlyThatAxis();
    void resizeClampsAtMinimumSize();
    void resizeDoesNotAccumulateDrift();
    void deletedOverlayHasNoHandles();
    void hoveredIndexIsClampedWhenOverlaysShrink();
    void saveHandlesScreenshotForManualReview();

    // 等级落库值的稳定性
    void gradeComboKeepsStoredValueStable();

    // 工具栏图标
    void everyGlyphRendersSomething();
    void glyphsAreDistinct();
    void iconIsThemedNotHardcoded();

private:
    static constexpr double kEps = 1e-6;
};

void DrGuiTest::themeInstallsWithoutCrash() {
    const QPalette palette = Theme::darkPalette();
    for (const QPalette::ColorGroup group : {QPalette::Active, QPalette::Inactive}) {
        QCOMPARE(palette.color(group, QPalette::Window), QColor(Theme::Dark::kWindow));
        QCOMPARE(palette.color(group, QPalette::Base), QColor(Theme::Dark::kPanel));
        QCOMPARE(palette.color(group, QPalette::Text), QColor(Theme::Dark::kText));
    }
    QCOMPARE(palette.color(QPalette::Disabled, QPalette::Window),
             QColor(Theme::Dark::kWindow));
    QCOMPARE(palette.color(QPalette::Disabled, QPalette::Text),
             QColor(Theme::Dark::kDisabled));
    QCOMPARE(palette.color(QPalette::Disabled, QPalette::WindowText),
             QColor(Theme::Dark::kDisabled));
    QCOMPARE(palette.color(QPalette::Active, QPalette::Highlight).name(),
             QString::fromLatin1(Theme::Dark::kSelection));

    const QString sheet = Theme::darkStyleSheet();
    QVERIFY(!sheet.contains(QStringLiteral("%(")));
    QVERIFY(sheet.contains(QStringLiteral("#2563EB")));
    QVERIFY(sheet.contains(QStringLiteral("QToolButton:checked")));

    const QPalette light = Theme::lightPalette();
    QCOMPARE(light.color(QPalette::Active, QPalette::Base), QColor(Theme::Light::kPanel));
    QCOMPARE(light.color(QPalette::Active, QPalette::Text), QColor(Theme::Light::kText));
    const QString lightSheet = Theme::lightStyleSheet();
    QVERIFY(!lightSheet.contains(QStringLiteral("%(")));
    QVERIFY(lightSheet.contains(QString::fromLatin1(Theme::Light::kWindow)));
}

void DrGuiTest::emptyCanvasStartsAtFullRange() {
    ImageCanvas canvas;
    canvas.resize(400, 300);
    QVERIFY(!canvas.hasImage());

    QCOMPARE(canvas.windowWidth(), 65535);
    QCOMPARE(canvas.windowLevel(), 32768);
    QVERIFY(canvas.isCrosshairVisible());

    QVERIFY(canvas.viewToImage(QPointF(10, 10)).isNull());
    QCOMPARE(canvas.rawValueAtImage(QPointF(10, 10)), -1);
    canvas.fitToView();
    canvas.fitToWidth();
    canvas.zoomBy(2.0);
    canvas.resetView();
    QVERIFY(canvas.zoom() > 0.0);
}

void DrGuiTest::loadingImageSetsDefaultWindowLevel() {
    ImageCanvas canvas;
    canvas.resize(400, 300);
    canvas.setImage(makeTestImage(64, 48));

    QVERIFY(canvas.hasImage());
    QCOMPARE(canvas.image().width(), 64);
    QCOMPARE(canvas.image().bitDepth(), 16);

    QVERIFY(canvas.windowWidth() > 0);
    QVERIFY(canvas.windowWidth() < 65535);

    const double zoom = canvas.zoom();
    QVERIFY(zoom > 0.0);
    QVERIFY(canvas.zoom() <= 8.0);

    QVERIFY(canvas.spacing().isCalibrated());
}

void DrGuiTest::defaultWindowLevelFromDicomInitializesReset() {
    ImageCanvas canvas;
    canvas.resize(400, 300);
    canvas.setImage(makeTestImage(64, 48));

    canvas.setDefaultWindowLevel(4096, 2048);
    QCOMPARE(canvas.windowWidth(), 4096);
    QCOMPARE(canvas.windowLevel(), 2048);
    QCOMPARE(canvas.lut().defaultWindowWidth(), 4096);

    canvas.setWindowLevel(1000, 500);
    QCOMPARE(canvas.windowWidth(), 1000);
    canvas.resetWindowLevel();
    QCOMPARE(canvas.windowWidth(), 4096);
    QCOMPARE(canvas.windowLevel(), 2048);
}

void DrGuiTest::decodeRawReadsDicomSpacingAndWindowLevel() {
#if WELD_HAVE_GDCM
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("probe_spacing.dcm"));
    const QByteArray bytes = weld::buildProbeDicomWithSpacingAndWindowLevel();
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(bytes), qint64(bytes.size()));
    }

    const weld::dr::io::RawImage raw = weld::dr::io::decodeRaw(path);
    QVERIFY2(raw.ok(), qPrintable(raw.error));

    QVERIFY(raw.spacing.isCalibrated());
    QCOMPARE(int(raw.spacing.source()), int(PixelSpacing::Source::kDicomTag));
    QVERIFY(std::abs(raw.spacing.xMillimeters() - 0.0313) < 1e-6);

    QVERIFY(raw.windowWidth.has_value());
    QVERIFY(raw.windowLevel.has_value());
    QCOMPARE(int(std::lround(*raw.windowWidth)), 65535);
    QCOMPARE(int(std::lround(*raw.windowLevel)), 32767);

    QVERIFY2(raw.tags.size() >= 10,
             qPrintable(QStringLiteral("只采集到 %1 个 Tag").arg(raw.tags.size())));
    const auto byName = [&raw](const QString& name) {
        for (auto it = raw.tags.constBegin(); it != raw.tags.constEnd(); ++it) {
            const QVariantMap entry = it.value().toMap();
            if (entry.value(QStringLiteral("name")).toString() == name) return entry;
        }
        return QVariantMap{};
    };
    const QVariantMap rows = byName(QStringLiteral("Rows"));
    QVERIFY2(!rows.isEmpty(), "没采集到 (0028,0010) Rows");
    QCOMPARE(rows.value(QStringLiteral("vr")).toString(), QStringLiteral("US"));
    QCOMPARE(rows.value(QStringLiteral("value")).toString(), QStringLiteral("8"));
    QCOMPARE(rows.value(QStringLiteral("name_zh")).toString(), QStringLiteral("图像行数"));

    const QVariantMap spacingTag = byName(QStringLiteral("PixelSpacing"));
    QVERIFY(!spacingTag.isEmpty());
    QCOMPARE(spacingTag.value(QStringLiteral("value")).toString(),
             QStringLiteral("0.0313 / 0.0313"));
#else
    QSKIP("当前构建未启用 GDCM");
#endif
}

void DrGuiTest::decodeRawUsesFallbackSpacingForBitmaps() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("plain.png"));
    QImage image(16, 16, QImage::Format_RGB888);
    image.fill(Qt::gray);
    QVERIFY(image.save(path, "PNG"));

    const weld::dr::io::RawImage raw = weld::dr::io::decodeRaw(path);
    QVERIFY2(raw.ok(), qPrintable(raw.error));
    QVERIFY(raw.spacing.isCalibrated());
    QCOMPARE(int(raw.spacing.source()), int(PixelSpacing::Source::kFallback));
    QVERIFY(std::abs(raw.spacing.xMillimeters() - 0.0313) < 1e-6);

    QVERIFY(!raw.windowWidth.has_value());
    QVERIFY(!raw.windowLevel.has_value());
}

void DrGuiTest::decodeRawDecodesGb18030Text() {
#if WELD_HAVE_GDCM
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("probe_gb.dcm"));
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(weld::buildProbeDicomWithChineseText()) > 0);
    }

    const weld::dr::io::RawImage raw = weld::dr::io::decodeRaw(path);
    QVERIFY2(raw.ok(), qPrintable(raw.error));

    QVariantMap chinese;
    for (auto it = raw.tags.constBegin(); it != raw.tags.constEnd(); ++it) {
        const QVariantMap entry = it.value().toMap();
        if (entry.value(QStringLiteral("vr")).toString() == QStringLiteral("PN") &&
            entry.value(QStringLiteral("group")).toString() == QStringLiteral("0010")) {
            chinese = entry;
            break;
        }
    }
    QVERIFY2(!chinese.isEmpty(), "没找到 (0010,A000)");
    QCOMPARE(chinese.value(QStringLiteral("value")).toString(),
             QStringLiteral("荆州市世纪派创石油机械检测有限公司"));
    QCOMPARE(chinese.value(QStringLiteral("name_zh")).toString(),
             QStringLiteral("项目名称/管线名称"));
#else
    QSKIP("当前构建未启用 GDCM");
#endif
}

void DrGuiTest::decodeRawHandlesNonAsciiPath() {
#if WELD_HAVE_GDCM
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString sub = dir.filePath(QStringLiteral("焊缝_底片"));
    QVERIFY(QDir().mkpath(sub));
    const QString path = sub + QStringLiteral("/probe_utf8.dcm");
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(weld::buildProbeDicom()) > 0);
    }

    const weld::dr::io::RawImage raw = weld::dr::io::decodeRaw(path);
    QVERIFY2(raw.ok(), qPrintable(raw.error));
    QCOMPARE(raw.image.width(), 8);
    QCOMPARE(raw.image.height(), 8);
#else
    QSKIP("当前构建未启用 GDCM");
#endif
}

void DrGuiTest::fitAndZoomKeepZoomInRange() {
    ImageCanvas canvas;
    canvas.resize(400, 300);
    canvas.setImage(makeTestImage(64, 48));

    canvas.setZoom(100.0);
    QVERIFY(canvas.zoom() <= 8.0 + kEps);
    canvas.setZoom(0.0001);
    QVERIFY(canvas.zoom() >= 0.10 - kEps);

    canvas.fitToView();
    QVERIFY(canvas.zoom() > 0.0);
    canvas.fitToWidth();
    QVERIFY(canvas.zoom() > 0.0);
    canvas.zoomToActualSize();
    QVERIFY(qAbs(canvas.zoom() - 1.0) < 1e-6);

    const QPointF viewOfCenter = canvas.imageToView(QPointF(32, 24));
    const QPointF back = canvas.viewToImage(viewOfCenter);
    QVERIFY2(qAbs(back.x() - 32.0) < 1e-6, "1:1 下坐标换算应无损");
    QVERIFY2(qAbs(back.y() - 24.0) < 1e-6, "1:1 下坐标换算应无损");
}

void DrGuiTest::zoomAnchorKeepsPointUnderMouse() {
    ImageCanvas canvas;
    canvas.resize(400, 300);
    canvas.show();
    canvas.setImage(makeTestImage(900, 700));
    canvas.zoomToActualSize();
    QVERIFY(canvas.horizontalScrollBar()->maximum() > 0);

    const QPointF anchorView(150.0, 120.0);
    const QPointF imageBefore = canvas.viewToImage(anchorView);

    canvas.setZoom(4.0, anchorView);
    const QPointF imageAfter = canvas.viewToImage(anchorView);

    QVERIFY2(qAbs(imageAfter.x() - imageBefore.x()) <= 1.0,
             qPrintable(QStringLiteral("锚点 x 漂移 %1").arg(imageBefore.x() - imageAfter.x())));
    QVERIFY2(qAbs(imageAfter.y() - imageBefore.y()) <= 1.0,
             qPrintable(QStringLiteral("锚点 y 漂移 %1").arg(imageBefore.y() - imageAfter.y())));
}

void DrGuiTest::wheelZoomUsesConfiguredStep() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(400, 300));
    canvas.resize(600, 500);
    canvas.fitToView();
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    const auto wheel = [&canvas](int delta) {
        const QPointF pos(100.0, 100.0);
        QWheelEvent event(pos, canvas.mapToGlobal(pos.toPoint()), QPoint(0, 0),
                          QPoint(0, delta), Qt::NoButton, Qt::ControlModifier,
                          Qt::NoScrollPhase,  false);
        QApplication::sendEvent(canvas.viewport(), &event);
    };

    QCOMPARE(canvas.wheelZoomStepPercent(), 15);
    canvas.setZoom(1.0);
    wheel(120);
    QVERIFY2(std::abs(canvas.zoom() - 1.15) < 1e-6,
             qPrintable(QStringLiteral("一格后 zoom=%1，应为 1.15").arg(canvas.zoom())));

    canvas.setWheelZoomStepPercent(50);
    QCOMPARE(canvas.wheelZoomStepPercent(), 50);
    canvas.setZoom(1.0);
    wheel(120);
    QVERIFY2(std::abs(canvas.zoom() - 1.5) < 1e-6,
             qPrintable(QStringLiteral("一格后 zoom=%1，应为 1.5").arg(canvas.zoom())));

    wheel(-120);
    QVERIFY2(std::abs(canvas.zoom() - 1.0) < 1e-6,
             qPrintable(QStringLiteral("反向一格后 zoom=%1，应回到 1.0").arg(canvas.zoom())));
}

void DrGuiTest::wheelGestureMapping() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(2000, 2000));
    canvas.resize(300, 300);
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));
    canvas.zoomToActualSize();

    const auto sendWheel = [&canvas](int dy, int dx, Qt::KeyboardModifiers mods) {
        const QPointF pos(200.0, 150.0);
        QWheelEvent event(pos, canvas.mapToGlobal(pos.toPoint()), QPoint(0, 0), QPoint(dx, dy),
                          Qt::NoButton, mods, Qt::NoScrollPhase,  false);
        QApplication::sendEvent(canvas.viewport(), &event);
    };

    QVERIFY(canvas.verticalScrollBar()->maximum() > 0);
    canvas.verticalScrollBar()->setValue(canvas.verticalScrollBar()->maximum());
    const int vBefore = canvas.verticalScrollBar()->value();
    sendWheel(120, 0, Qt::NoModifier);
    QCOMPARE(canvas.verticalScrollBar()->value(), vBefore - 120);

    QVERIFY(canvas.horizontalScrollBar()->maximum() > 0);
    canvas.horizontalScrollBar()->setValue(canvas.horizontalScrollBar()->maximum());
    const int hBefore = canvas.horizontalScrollBar()->value();
    sendWheel(120, 0, Qt::ShiftModifier);
    QCOMPARE(canvas.horizontalScrollBar()->value(), hBefore - 120);

    const double zoomBefore = canvas.zoom();
    sendWheel(120, 0, Qt::ControlModifier);
    QVERIFY(canvas.zoom() > zoomBefore);
    const double zoomAfter = canvas.zoom();
    sendWheel(-120, 0, Qt::NoModifier);
    QCOMPARE(canvas.zoom(), zoomAfter);
}

void DrGuiTest::panToolDragsTheView() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(2000, 2000));
    canvas.resize(300, 300);
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));
    canvas.zoomToActualSize();
    canvas.setToolMode(ImageCanvas::ToolMode::kPan);

    const int hBefore = canvas.horizontalScrollBar()->value();
    const int vBefore = canvas.verticalScrollBar()->value();

    const QPointF from = canvas.mapFromScene(QPointF(500, 400));
    const QPointF to = canvas.mapFromScene(QPointF(400, 320));
    const auto send = [&canvas](QEvent::Type type, const QPointF& p, Qt::MouseButton button,
                                Qt::MouseButtons buttons) {
        QMouseEvent event(type, p, p, p, button, buttons, Qt::NoModifier);
        QApplication::sendEvent(canvas.viewport(), &event);
    };
    send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);

    QVERIFY2(canvas.horizontalScrollBar()->value() != hBefore ||
                 canvas.verticalScrollBar()->value() != vBefore,
             "「拖动画布」工具没有平移视图");
    QVERIFY(canvas.horizontalScrollBar()->value() > hBefore);
    QVERIFY(canvas.verticalScrollBar()->value() > vBefore);
}

void DrGuiTest::zoomInSurvivesViewportResize() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(900, 700));
    canvas.resize(600, 500);
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));
    canvas.fitToView();
    const double fit = canvas.zoom();

    const auto wheel = [&canvas](int delta) {
        const QPointF pos(200.0, 200.0);
        QWheelEvent event(pos, canvas.mapToGlobal(pos.toPoint()), QPoint(0, 0),
                          QPoint(0, delta), Qt::NoButton, Qt::ControlModifier,
                          Qt::NoScrollPhase,  false);
        QApplication::sendEvent(canvas.viewport(), &event);
    };
    wheel(120);
    const double zoomed = canvas.zoom();
    QVERIFY2(zoomed > fit, "滚轮放大没有生效");

    canvas.resize(canvas.width() - 40, canvas.height() - 40);
    QCoreApplication::processEvents();
    QVERIFY2(std::abs(canvas.zoom() - zoomed) < 1e-9,
             qPrintable(QStringLiteral("窗口尺寸变化把放大结果从 %1 拽回 %2")
                            .arg(zoomed)
                            .arg(canvas.zoom())));

    canvas.fitToView();
    canvas.resize(canvas.width() / 2, canvas.height() / 2);
    QCoreApplication::processEvents();
    const double fitNow = std::min(canvas.viewport()->width() / 900.0,
                                   canvas.viewport()->height() / 700.0);
    const double expected = std::min(8.0, std::max(0.10, fitNow));
    QVERIFY2(std::abs(canvas.zoom() - expected) < 1e-6,
             qPrintable(QStringLiteral("fit 状态下 resize 没有重适配：zoom=%1 期望=%2")
                            .arg(canvas.zoom())
                            .arg(expected)));
}

void DrGuiTest::centerStaysOnImageWhenFitting() {
    ImageCanvas canvas;
    canvas.resize(400, 300);
    canvas.show();
    canvas.setImage(makeTestImage(1000, 800));

    const QPointF center = canvas.centerImagePos();
    const double tolerance = 1.0 / canvas.zoom() + 1e-6;
    QVERIFY2(qAbs(center.x() - 500.0) <= tolerance,
             qPrintable(QStringLiteral("适配后中心 x=%1，应接近 500").arg(center.x())));
    QVERIFY2(qAbs(center.y() - 400.0) <= tolerance,
             qPrintable(QStringLiteral("适配后中心 y=%1，应接近 400").arg(center.y())));
}

void DrGuiTest::coordinateRoundTrip() {
    ImageCanvas canvas;
    canvas.resize(400, 300);
    canvas.setImage(makeTestImage(64, 48));
    canvas.fitToView();

    const QList<QPointF> points = {
        QPointF(0, 0), QPointF(1, 1), QPointF(63, 47), QPointF(32, 24), QPointF(10.5, 20.25),
    };
    for (const QPointF& image : points) {
        const QPointF view = canvas.imageToView(image);
        const QPointF back = canvas.viewToImage(view);
        QVERIFY2(qAbs(back.x() - image.x()) < 1e-3, "view→image 往返误差过大（x）");
        QVERIFY2(qAbs(back.y() - image.y()) < 1e-3, "view→image 往返误差过大（y）");
    }
}

void DrGuiTest::invertedOnlyChangesLut() {
    ImageCanvas canvas;
    canvas.resize(400, 300);
    const ImageData original = makeTestImage(64, 48);
    canvas.setImage(original);

    const int widthBefore = canvas.windowWidth();
    const int levelBefore = canvas.windowLevel();
    const quint16 sample = original.valueAt(10, 10);

    canvas.setInverted(true);
    QVERIFY(canvas.isInverted());
    QCOMPARE(canvas.windowWidth(), widthBefore);
    QCOMPARE(canvas.windowLevel(), levelBefore);
    QCOMPARE(int(canvas.image().valueAt(10, 10)), int(sample));

    canvas.setInverted(false);
    QVERIFY(!canvas.isInverted());
    QCOMPARE(int(canvas.image().valueAt(10, 10)), int(sample));
}

void DrGuiTest::rawValueLookupRespectsBounds() {
    ImageCanvas canvas;
    const ImageData image = makeTestImage(16, 16);
    canvas.setImage(image);

    QCOMPARE(canvas.rawValueAtImage(QPointF(0, 0)), int(image.valueAt(0, 0)));
    QCOMPARE(canvas.rawValueAtImage(QPointF(15.5, 15.5)), int(image.valueAt(15, 15)));
    QCOMPARE(canvas.rawValueAtImage(QPointF(-1, 0)), -1);
    QCOMPARE(canvas.rawValueAtImage(QPointF(1000, 1000)), -1);
}


void DrGuiTest::rotateFourTimesReturnsToOriginal() {
    ImageCanvas canvas;
    canvas.resize(400, 300);
    const ImageData original = makeTestImage(60, 40);
    canvas.setImage(original);

    for (int i = 0; i < 4; ++i) canvas.rotateQuarter(1);

    QVERIFY(canvas.image().width() == original.width());
    QVERIFY(canvas.image().height() == original.height());
    for (int y = 0; y < original.height(); ++y) {
        for (int x = 0; x < original.width(); ++x) {
            QCOMPARE(int(canvas.image().valueAt(x, y)), int(original.valueAt(x, y)));
        }
    }
    QCOMPARE(canvas.quarterTurns(), 0);
}

void DrGuiTest::rotateSwapsDimensions() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(60, 40));
    QCOMPARE(canvas.transformedSize(), QSize(60, 40));

    canvas.rotateQuarter(1);
    QCOMPARE(canvas.transformedSize(), QSize(40, 60));
    QCOMPARE(canvas.quarterTurns(), 1);

    canvas.rotateQuarter(1);
    QCOMPARE(canvas.transformedSize(), QSize(60, 40));
    QCOMPARE(canvas.quarterTurns(), 2);

    canvas.rotateQuarter(1);
    canvas.rotateQuarter(1);
    QCOMPARE(canvas.quarterTurns(), 0);
    QCOMPARE(canvas.transformedSize(), QSize(60, 40));

    canvas.rotateQuarter(-1);
    QCOMPARE(canvas.quarterTurns(), 3);
}

void DrGuiTest::rotateByStepMatchesGeometryHelper() {
    ImageCanvas canvas;
    const ImageData original = makeTestImage(60, 40);
    canvas.setImage(original);

    canvas.rotateQuarter(1);
    QCOMPARE(canvas.transformedSize(), QSize(original.height(), original.width()));

    for (int j = 0; j < original.height(); ++j) {
        for (int i = 0; i < original.width(); ++i) {
            const int ti = original.height() - 1 - j;
            const int tj = i;
            QCOMPARE(int(canvas.image().valueAt(ti, tj)),
                     int(original.valueAt(i, j)));
        }
    }

    QCOMPARE(int(canvas.image().valueAt(0, 0)),
             int(original.valueAt(0, original.height() - 1)));
    QCOMPARE(int(canvas.image().valueAt(canvas.image().width() - 1, 0)),
             int(original.valueAt(0, 0)));
}

void DrGuiTest::mirrorTwiceIsIdentity() {
    ImageCanvas canvas;
    const ImageData original = makeTestImage(60, 40);
    canvas.setImage(original);

    canvas.mirrorHorizontal();
    QVERIFY(canvas.isMirroredHorizontally());
    canvas.mirrorHorizontal();
    QVERIFY(!canvas.isMirroredHorizontally());

    for (int y = 0; y < original.height(); ++y) {
        for (int x = 0; x < original.width(); ++x) {
            QCOMPARE(int(canvas.image().valueAt(x, y)), int(original.valueAt(x, y)));
        }
    }
}

void DrGuiTest::mirrorMirrorsPixels() {
    ImageCanvas canvas;
    const ImageData original = makeTestImage(60, 40);
    canvas.setImage(original);

    canvas.mirrorHorizontal();
    for (int y = 0; y < original.height(); ++y) {
        for (int x = 0; x < original.width(); ++x) {
            QCOMPARE(int(canvas.image().valueAt(x, y)),
                     int(original.valueAt(original.width() - 1 - x, y)));
        }
    }

    canvas.resetView();
    QVERIFY(!canvas.isMirroredHorizontally());
    canvas.mirrorVertical();
    for (int y = 0; y < original.height(); ++y) {
        for (int x = 0; x < original.width(); ++x) {
            QCOMPARE(int(canvas.image().valueAt(x, y)),
                     int(original.valueAt(x, original.height() - 1 - y)));
        }
    }
}

void DrGuiTest::transformResetsOnNewImage() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(60, 40));
    canvas.rotateQuarter(1);
    canvas.mirrorHorizontal();
    canvas.setInverted(true);
    QVERIFY(canvas.quarterTurns() != 0);

    const ImageData next = makeTestImage(50, 30);
    canvas.setImage(next);

    QCOMPARE(canvas.quarterTurns(), 0);
    QVERIFY(!canvas.isMirroredHorizontally());
    QVERIFY(!canvas.isMirroredVertically());
    QVERIFY(!canvas.isInverted());
    QCOMPARE(canvas.transformedSize(), QSize(50, 30));

    for (int y = 0; y < 30; ++y) {
        for (int x = 0; x < 50; ++x) {
            QCOMPARE(int(canvas.image().valueAt(x, y)), int(next.valueAt(x, y)));
        }
    }
}

void DrGuiTest::rotationDoesNotLosePixelValues() {
    ImageCanvas canvas;
    ImageData ramp = ImageData::create(64, 32);
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 64; ++x) {
            ramp.setValueAt(x, y, quint16(y * 64 + x));
        }
    }
    canvas.setImage(ramp);

    const QVector<quint32> before = ramp.histogram();
    canvas.rotateQuarter(1);
    const QVector<quint32> after = canvas.image().histogram();
    QCOMPARE(before.size(), after.size());
    for (int value = 0; value < before.size(); ++value) {
        QCOMPARE(int(after.at(value)), int(before.at(value)));
    }
    QCOMPARE(int(canvas.image().maxValue()), 2047);
}

void DrGuiTest::defectPanelStandardRoundTrip() {
    using weld::DefectPanel;
    DefectPanel panel;

    QVERIFY(!panel.standard().isEmpty());

    panel.setStandard(QStringLiteral("ASME V"));
    QCOMPARE(panel.standard(), QStringLiteral("ASME V"));

    panel.setStandard(QStringLiteral("Q/YC 1001-2018"));
    QCOMPARE(panel.standard(), QStringLiteral("Q/YC 1001-2018"));

    panel.setStandard(QString());
    QCOMPARE(panel.standard(), QStringLiteral("Q/YC 1001-2018"));
}

void DrGuiTest::defectEditDialogReadsFields() {
    weld::DefectEditDialog::Initial initial;
    initial.className = QStringLiteral("气孔");
    initial.severity = 2;
    initial.overLimit = true;
    initial.source = QStringLiteral("REVIEW");

    weld::DefectEditDialog dialog({QStringLiteral("气孔"), QStringLiteral("裂纹")}, initial,
                                   false);
    QCOMPARE(dialog.className(), QStringLiteral("气孔"));
    QVERIFY(dialog.severity().has_value());
    QCOMPARE(*dialog.severity(), 2);
    QVERIFY(dialog.overLimit().has_value());
    QCOMPARE(*dialog.overLimit(), true);
    QCOMPARE(dialog.source(), QStringLiteral("REVIEW"));
    QCOMPARE(dialog.action(), weld::DefectEditDialog::Action::kNone);

    weld::DefectEditDialog::Initial pending;
    pending.className = QStringLiteral("气孔");
    pending.severity = std::nullopt;
    pending.overLimit = std::nullopt;
    weld::DefectEditDialog dialog2({QStringLiteral("气孔")}, pending,  true);
    QVERIFY(!dialog2.severity().has_value());
    QVERIFY(!dialog2.overLimit().has_value());
    QCOMPARE(dialog2.className(), QStringLiteral("气孔"));
}


void DrGuiTest::overlayRectNormalizesCorners() {
    DefectOverlay overlay;
    overlay.cornerA = QPointF(30, 40);
    overlay.cornerB = QPointF(10, 20);

    const QRectF rect = overlay.rect();
    QVERIFY(qAbs(rect.left() - 10) < 1e-9);
    QVERIFY(qAbs(rect.top() - 20) < 1e-9);
    QVERIFY(qAbs(rect.width() - 20) < 1e-9);
    QVERIFY(qAbs(rect.height() - 20) < 1e-9);
    QVERIFY(!overlay.isNull());

    DefectOverlay empty;
    QVERIFY(empty.isNull());
    QVERIFY(empty.rect().isEmpty());
}

void DrGuiTest::overlayTransformIsInvertible() {
    const int w = 100;
    const int h = 60;
    DefectOverlay overlay;
    overlay.cornerA = QPointF(20, 10);
    overlay.cornerB = QPointF(50, 40);

    for (int turns = 0; turns < 4; ++turns) {
        const QSize rotated = Geometry::rotatedSize(w, h, turns);
        const DefectOverlay once = overlay.transformed(turns, false, false, w, h);
        const DefectOverlay back =
            once.transformed(4 - turns, false, false, rotated.width(), rotated.height());
        QVERIFY2(qAbs(back.cornerA.x() - overlay.cornerA.x()) < 1e-6,
                 qPrintable(QStringLiteral("turns=%1 角点 A.x 不可逆").arg(turns)));
        QVERIFY2(qAbs(back.cornerB.y() - overlay.cornerB.y()) < 1e-6,
                 qPrintable(QStringLiteral("turns=%1 角点 B.y 不可逆").arg(turns)));
    }

    const DefectOverlay mirrored = overlay.transformed(0, true, false, w, h);
    const DefectOverlay twice = mirrored.transformed(0, true, false, w, h);
    QVERIFY(qAbs(twice.cornerA.x() - overlay.cornerA.x()) < 1e-6);
}

void DrGuiTest::overlayTransformFollowsPixelRotation() {
    const int w = 6;
    const int h = 4;

    ImageData ramp = ImageData::create(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) ramp.setValueAt(x, y, quint16(y * w + x));

    ImageCanvas canvas;
    canvas.setImage(ramp);

    DefectOverlay overlay;
    overlay.cornerA = QPointF(1, 1);
    overlay.cornerB = QPointF(3, 2);
    canvas.setDefectOverlays({overlay});

    canvas.rotateQuarter(1);
    const QRectF rect = canvas.defectOverlays().first().rect();
    QVERIFY2(qAbs(rect.left() - 1) < 1e-6, qPrintable(QStringLiteral("旋转后 left=%1").arg(rect.left())));
    QVERIFY2(qAbs(rect.top() - 1) < 1e-6, qPrintable(QStringLiteral("旋转后 top=%1").arg(rect.top())));
    QVERIFY2(qAbs(rect.right() - 2) < 1e-6, qPrintable(QStringLiteral("旋转后 right=%1").arg(rect.right())));
    QVERIFY2(qAbs(rect.bottom() - 3) < 1e-6, qPrintable(QStringLiteral("旋转后 bottom=%1").arg(rect.bottom())));
    QVERIFY2(qAbs(rect.width() - 1) < 1e-6, "旋转后框宽应等于原高");
    QVERIFY2(qAbs(rect.height() - 2) < 1e-6, "旋转后框高应等于原宽");
}

void DrGuiTest::overlayColorsAndLineWidth() {
    DefectOverlay plain;
    QVERIFY(overlayLineWidth(plain) == 2);
    plain.selected = true;
    QVERIFY(overlayLineWidth(plain) > 2);

    DefectOverlay over;
    over.overLimit = true;
    QVERIFY(overlayColor(over) != plain.color);

    DefectOverlay deleted;
    deleted.deleted = true;
    QVERIFY(overlayColor(deleted) != plain.color);

    DefectOverlay both;
    both.deleted = true;
    both.overLimit = true;
    QCOMPARE(overlayColor(both), overlayColor(over));
}

void DrGuiTest::overlayBoundingHasNoLabelArea() {
    DefectOverlay overlay;
    overlay.cornerA = QPointF(10, 10);
    overlay.cornerB = QPointF(60, 40);
    overlay.label = QStringLiteral("一个很长很长的类别名，以前会换行占很大一块");
    overlay.label2 = QStringLiteral("95% 2级 12.3mm");

    CanvasOverlayItem item(overlay);
    const QRectF rect = item.boundingRect();
    QCOMPARE(rect.left(), 2.0);
    QCOMPARE(rect.top(), 2.0);
    QCOMPARE(rect.width(), 66.0);
    QCOMPARE(rect.height(), 46.0);
}

void DrGuiTest::canvasHitTestPrefersTopmost() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(200, 200));

    DefectOverlay first;
    first.cornerA = QPointF(10, 10);
    first.cornerB = QPointF(100, 100);
    DefectOverlay second;
    second.cornerA = QPointF(50, 50);
    second.cornerB = QPointF(150, 150);

    canvas.setDefectOverlays({first, second});
    QCOMPARE(canvas.overlayCount(), 2);

    QCOMPARE(canvas.hitTestOverlay(QPointF(60, 60)), 1);
    QCOMPARE(canvas.hitTestOverlay(QPointF(20, 20)), 0);
    QCOMPARE(canvas.hitTestOverlay(QPointF(190, 190)), -1);
}

void DrGuiTest::canvasOverlaySelectionClamps() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(100, 100));

    DefectOverlay overlay;
    overlay.cornerA = QPointF(1, 1);
    overlay.cornerB = QPointF(20, 20);
    canvas.setDefectOverlays({overlay});

    canvas.setSelectedOverlay(0);
    QCOMPARE(canvas.selectedOverlay(), 0);
    canvas.setSelectedOverlay(5);
    QCOMPARE(canvas.selectedOverlay(), -1);
    canvas.setSelectedOverlay(-1);
    QCOMPARE(canvas.selectedOverlay(), -1);
}

void DrGuiTest::canvasRotationMovesOverlayWithPixels() {
    ImageCanvas canvas;
    ImageData image = makeTestImage(50, 40);
    canvas.setImage(image);

    DefectOverlay overlay;
    overlay.cornerA = QPointF(0, 0);
    overlay.cornerB = QPointF(4, 3);
    canvas.setDefectOverlays({overlay});
    const QRectF before = canvas.defectOverlays().first().rect();

    canvas.rotateQuarter(1);
    const QRectF after = canvas.defectOverlays().first().rect();

    QVERIFY2(qAbs(after.width() - before.height()) < 1e-6, "旋转后框宽应等于原高");
    QVERIFY2(qAbs(after.height() - before.width()) < 1e-6, "旋转后框高应等于原宽");

    canvas.setImage(makeTestImage(30, 20));
    QCOMPARE(canvas.overlayCount(), 0);
    QCOMPARE(canvas.quarterTurns(), 0);
}

void DrGuiTest::hiddenOverlayIsNotHitOrEditable() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(400, 300));

    DefectOverlay hidden;
    hidden.cornerA = QPointF(50, 50);
    hidden.cornerB = QPointF(150, 150);
    hidden.hidden = true;

    DefectOverlay shown;
    shown.cornerA = QPointF(200, 200);
    shown.cornerB = QPointF(300, 280);

    canvas.setDefectOverlays({hidden, shown});

    QCOMPARE(canvas.hitTestOverlay(QPointF(100, 100)), -1);
    QCOMPARE(canvas.hitTestOverlay(QPointF(250, 240)), 1);
    QVERIFY(!canvas.isOverlayEditable(0));
    QVERIFY(canvas.isOverlayEditable(1));

    canvas.setOverlayOpacity(0.0);
    QCOMPARE(canvas.overlayOpacity(), 0.1);
    canvas.setOverlayOpacity(2.0);
    QCOMPARE(canvas.overlayOpacity(), 1.0);
}

void DrGuiTest::overlayKeyboardActions() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(400, 300));
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    DefectOverlay overlay;
    overlay.cornerA = QPointF(100, 100);
    overlay.cornerB = QPointF(200, 180);
    canvas.setDefectOverlays({overlay});
    canvas.setSelectedOverlay(0);

    QSignalSpy deleted(&canvas, &ImageCanvas::overlayDeleteRequested);
    QSignalSpy moved(&canvas, &ImageCanvas::overlayMoved);

    const auto sendKey = [&canvas](int key, Qt::KeyboardModifiers mods = Qt::NoModifier) {
        QKeyEvent event(QEvent::KeyPress, key, mods);
        QApplication::sendEvent(&canvas, &event);
    };

    sendKey(Qt::Key_Delete);
    QCOMPARE(deleted.count(), 1);
    QCOMPARE(deleted.first().at(0).toInt(), 0);

    sendKey(Qt::Key_Right);
    QCOMPARE(moved.count(), 1);
    QCOMPARE(moved.first().at(1).toPointF().x(), 101.0);
    sendKey(Qt::Key_Down, Qt::ShiftModifier);
    QCOMPARE(moved.count(), 2);
    QCOMPARE(moved.last().at(2).toPointF().y(), 190.0);
}

void DrGuiTest::undoRedoKeySignals() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(100, 100));
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    QSignalSpy undo(&canvas, &ImageCanvas::undoRequested);
    QSignalSpy redo(&canvas, &ImageCanvas::redoRequested);

    const auto sendKey = [&canvas](int key, Qt::KeyboardModifiers mods) {
        QKeyEvent event(QEvent::KeyPress, key, mods);
        QApplication::sendEvent(&canvas, &event);
    };

    sendKey(Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(undo.count(), 1);
    sendKey(Qt::Key_Y, Qt::ControlModifier);
    QCOMPARE(redo.count(), 1);
    sendKey(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(redo.count(), 2);

    sendKey(Qt::Key_Z, Qt::NoModifier);
    QCOMPARE(undo.count(), 1);
}

void DrGuiTest::propertyPanelInsertExternalTab() {
    PropertyPanel panel;
    QWidget* first = new QWidget();
    const int index = panel.insertExternalTab(0, QStringLiteral("缺陷复核"), first);
    QCOMPARE(index, 0);
    QCOMPARE(panel.externalTabCount(), 1);
    panel.setCurrentTab(0);
    QCOMPARE(panel.currentTab(), 0);

    QWidget* second = new QWidget();
    QCOMPARE(panel.insertExternalTab(1, QStringLiteral("附加"), second), 1);
    QCOMPARE(panel.externalTabCount(), 2);
    panel.setCurrentTab(1);
    QCOMPARE(panel.currentTab(), 1);

    QCOMPARE(panel.insertExternalTab(0, QStringLiteral("空"), nullptr), -1);
    QCOMPARE(panel.externalTabCount(), 2);

    panel.setCurrentTab(0);
    panel.setCurrentTab(99);
    QCOMPARE(panel.currentTab(), 0);
}

void DrGuiTest::fromQImageScalesEightBitBy257() {
    QImage source(4, 1, QImage::Format_Grayscale8);
    uchar* line = source.scanLine(0);
    for (int x = 0; x < 4; ++x) line[x] = uchar(x * 85);

    bool lossy = false;
    const ImageData image = ImageData::fromQImage(source, &lossy);
    QVERIFY(!image.isNull());
    QVERIFY(lossy);
    QCOMPARE(image.valueAt(0, 0), quint16(0));
    QCOMPARE(image.valueAt(1, 0), quint16(85 * 257));
    QCOMPARE(image.valueAt(2, 0), quint16(170 * 257));
    QCOMPARE(image.valueAt(3, 0), quint16(65535));
}

void DrGuiTest::fromQImageKeepsSixteenBitExact() {
    QImage source(4, 1, QImage::Format_Grayscale16);
    auto* line = reinterpret_cast<quint16*>(source.scanLine(0));
    for (int x = 0; x < 4; ++x) line[x] = quint16(1000 * (x + 1));

    bool lossy = true;
    const ImageData image = ImageData::fromQImage(source, &lossy);
    QVERIFY(!image.isNull());
    QVERIFY(!lossy);
    QCOMPARE(image.valueAt(2, 0), quint16(3000));
}

// 预览图是 8bit 有损 JPEG
void DrGuiTest::lossyImageIsMarkedSoMeasurementCanBeBlocked() {
    QImage preview(8, 8, QImage::Format_Grayscale8);
    for (int y = 0; y < 8; ++y) {
        uchar* line = preview.scanLine(y);
        for (int x = 0; x < 8; ++x) line[x] = uchar(((x * 7 + y * 3) / 4) * 4);
    }

    bool lossy = false;
    const ImageData image = ImageData::fromQImage(preview, &lossy);
    QVERIFY2(lossy, "8bit 输入必须标记为有损，否则黑度计会对压缩图给出一个「专业」的错误数");
    QVERIFY(image.minValue() < image.maxValue());

    QImage full(8, 8, QImage::Format_Grayscale16);
    for (int y = 0; y < 8; ++y) {
        auto* line = reinterpret_cast<quint16*>(full.scanLine(y));
        for (int x = 0; x < 8; ++x) line[x] = quint16(((x * 7 + y * 3) / 4) * 4);
    }
    bool fullLossy = true;
    ImageData::fromQImage(full, &fullLossy);
    QVERIFY(!fullLossy);
}


namespace {

struct OverlayCanvas {
    ImageCanvas canvas;

    OverlayCanvas() {
        canvas.setImage(makeTestImage(400, 300));
        canvas.resize(600, 500);
        canvas.fitToView();
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
    }

    // 在图像坐标 (xMin,yMin)-(xMax,yMax) 放一个框并选中它
    void place(double xMin, double yMin, double xMax, double yMax) {
        DefectOverlay overlay;
        overlay.setRect(QRectF(QPointF(xMin, yMin), QPointF(xMax, yMax)));
        overlay.label = QStringLiteral("气孔");
        canvas.setDefectOverlays({overlay});
    }

    QRectF currentRect() const { return canvas.defectOverlays().first().rect(); }

    // 取最后一次「移动 / 缩放」信号带出来的矩形
    static QRectF emittedRect(const QSignalSpy& spy) {
        if (spy.isEmpty()) return {};
        const QList<QVariant> args = spy.last();
        const QPointF topLeft = args.at(1).toPointF();
        const QPointF bottomRight = args.at(2).toPointF();
        return QRectF(topLeft, bottomRight).normalized();
    }

    // 模拟一次完整拖拽：从 from 按下，途经 to，在 to 松手
    void drag(const QPointF& from, const QPointF& to) {
        const QPointF viewFrom = canvas.mapFromScene(from);
        const QPointF viewTo = canvas.mapFromScene(to);
        const auto send = [this](QEvent::Type type, const QPointF& p, Qt::MouseButton button,
                                 Qt::MouseButtons buttons) {
            QMouseEvent e(type, p, p, p, button, buttons, Qt::NoModifier);
            QApplication::sendEvent(canvas.viewport(), &e);
        };
        send(QEvent::MouseButtonPress, viewFrom, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseMove, viewTo, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, viewTo, Qt::LeftButton, Qt::NoButton);
    }

    // 拖一次并把结果回灌到画布，模拟真实页面（ReviewPage 收到
    QRectF dragAndApply(const QPointF& from, const QPointF& to) {
        QSignalSpy resized(&canvas, &ImageCanvas::overlayResized);
        QSignalSpy moved(&canvas, &ImageCanvas::overlayMoved);
        drag(from, to);
        if (!resized.isEmpty()) {
            const QRectF rect = emittedRect(resized);
            applyRect(rect);
            return rect;
        }
        if (!moved.isEmpty()) {
            const QRectF rect = emittedRect(moved);
            applyRect(rect);
            return rect;
        }
        return canvas.defectOverlays().first().rect();
    }

    void applyRect(const QRectF& rect) {
        DefectOverlay overlay;
        overlay.setRect(rect);
        overlay.label = QStringLiteral("气孔");
        canvas.setDefectOverlays({overlay});
    }

    // 只移动鼠标（不按下），触发悬停逻辑
    void hover(const QPointF& imagePos) {
        const QPointF viewPos = canvas.mapFromScene(imagePos);
        QMouseEvent e(QEvent::MouseMove, viewPos, viewPos, viewPos, Qt::NoButton, Qt::NoButton,
                      Qt::NoModifier);
        QApplication::sendEvent(canvas.viewport(), &e);
    }
};

}

void DrGuiTest::hoveringOverlayReportsMoveCursor() {
    OverlayCanvas fixture;
    fixture.place(100, 100, 200, 180);

    fixture.hover(QPointF(150, 140));
    QCOMPARE(fixture.canvas.hoveredOverlay(), 0);
    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(150, 140)), Qt::SizeAllCursor);

    fixture.hover(QPointF(350, 260));
    QCOMPARE(fixture.canvas.hoveredOverlay(), -1);
    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(350, 260)), Qt::ArrowCursor);
}

void DrGuiTest::cornersReportResizeCursors() {
    OverlayCanvas fixture;
    fixture.place(100, 100, 200, 180);

    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(100, 100)), Qt::SizeFDiagCursor);
    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(200, 180)), Qt::SizeFDiagCursor);
    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(200, 100)), Qt::SizeBDiagCursor);
    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(100, 180)), Qt::SizeBDiagCursor);
    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(150, 100)), Qt::SizeVerCursor);
    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(150, 180)), Qt::SizeVerCursor);
    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(100, 140)), Qt::SizeHorCursor);
    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(200, 140)), Qt::SizeHorCursor);
}

void DrGuiTest::draggingBodyMovesTheWholeBox() {
    OverlayCanvas fixture;
    fixture.place(100, 100, 200, 180);
    const QRectF before = fixture.currentRect();

    QSignalSpy moved(&fixture.canvas, &ImageCanvas::overlayMoved);
    QSignalSpy resized(&fixture.canvas, &ImageCanvas::overlayResized);

    fixture.drag(QPointF(150, 140), QPointF(180, 160));

    QCOMPARE(moved.count(), 1);
    QVERIFY2(resized.isEmpty(), "拖框内部不该触发「缩放」信号");
    const QRectF after = OverlayCanvas::emittedRect(moved);
    QCOMPARE(after.width(), before.width());
    QCOMPARE(after.height(), before.height());
    QVERIFY(std::abs(after.left() - (before.left() + 30.0)) < 0.6);
    QVERIFY(std::abs(after.top() - (before.top() + 20.0)) < 0.6);
}

void DrGuiTest::draggingCornerResizesKeepingOppositeCorner() {
    OverlayCanvas fixture;
    fixture.place(100, 100, 200, 180);

    QSignalSpy resized(&fixture.canvas, &ImageCanvas::overlayResized);
    QSignalSpy moved(&fixture.canvas, &ImageCanvas::overlayMoved);

    fixture.drag(QPointF(200, 180), QPointF(260, 240));

    QCOMPARE(resized.count(), 1);
    QVERIFY2(moved.isEmpty(), "拖角应该报「缩放」而不是「移动」");
    const QRectF after = OverlayCanvas::emittedRect(resized);
    QVERIFY2(std::abs(after.left() - 100.0) < 0.6, "对角的左边被挪动了");
    QVERIFY2(std::abs(after.top() - 100.0) < 0.6, "对角的上边被挪动了");
    QVERIFY(std::abs(after.right() - 260.0) < 0.6);
    QVERIFY(std::abs(after.bottom() - 240.0) < 0.6);
}

void DrGuiTest::draggingEdgeResizesOnlyThatAxis() {
    OverlayCanvas fixture;
    fixture.place(100, 100, 200, 180);

    QSignalSpy resized(&fixture.canvas, &ImageCanvas::overlayResized);
    fixture.drag(QPointF(200, 140), QPointF(280, 140));
    QCOMPARE(resized.count(), 1);
    const QRectF after = OverlayCanvas::emittedRect(resized);
    QVERIFY(std::abs(after.left() - 100.0) < 0.6);
    QVERIFY(std::abs(after.top() - 100.0) < 0.6);
    QVERIFY(std::abs(after.bottom() - 180.0) < 0.6);
    QVERIFY2(std::abs(after.right() - 280.0) < 0.6, "右边没有跟到鼠标");
}

void DrGuiTest::resizeClampsAtMinimumSize() {
    OverlayCanvas fixture;
    fixture.place(100, 100, 200, 180);

    QSignalSpy resized(&fixture.canvas, &ImageCanvas::overlayResized);
    fixture.drag(QPointF(200, 180), QPointF(20, 20));
    QCOMPARE(resized.count(), 1);
    const QRectF after = OverlayCanvas::emittedRect(resized);
    QVERIFY2(after.width() >= 1.0, "宽度被拖成了 0 或负数");
    QVERIFY2(after.height() >= 1.0, "高度被拖成了 0 或负数");
    QVERIFY2(std::abs(after.left() - 100.0) < 0.6,
             qPrintable(QStringLiteral("左上角跑了：left=%1").arg(after.left())));
    QVERIFY2(std::abs(after.top() - 100.0) < 0.6,
             qPrintable(QStringLiteral("左上角跑了：top=%1").arg(after.top())));
}

void DrGuiTest::resizeDoesNotAccumulateDrift() {
    OverlayCanvas fixture;
    fixture.place(100, 100, 200, 180);

    QRectF after;
    for (int i = 0; i < 10; ++i) {
        after = fixture.dragAndApply(QPointF(200, 180), QPointF(205, 185));
        after = fixture.dragAndApply(QPointF(205, 185), QPointF(200, 180));
    }
    QVERIFY2(std::abs(after.right() - 200.0) < 1.0,
             qPrintable(QStringLiteral("往返十次后右边漂到了 %1").arg(after.right())));
    QVERIFY2(std::abs(after.bottom() - 180.0) < 1.0,
             qPrintable(QStringLiteral("往返十次后下边漂到了 %1").arg(after.bottom())));
}

void DrGuiTest::deletedOverlayHasNoHandles() {
    OverlayCanvas fixture;
    DefectOverlay overlay;
    overlay.setRect(QRectF(QPointF(100, 100), QPointF(200, 180)));
    overlay.deleted = true;
    fixture.canvas.setDefectOverlays({overlay});

    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(100, 100)), Qt::ArrowCursor);
    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(150, 140)), Qt::ArrowCursor);
}

void DrGuiTest::hoveredIndexIsClampedWhenOverlaysShrink() {
    OverlayCanvas fixture;
    fixture.place(100, 100, 200, 180);
    fixture.hover(QPointF(150, 140));
    QCOMPARE(fixture.canvas.hoveredOverlay(), 0);

    fixture.canvas.setDefectOverlays({});
    QCOMPARE(fixture.canvas.hoveredOverlay(), -1);
}

void DrGuiTest::saveHandlesScreenshotForManualReview() {
    OverlayCanvas fixture;
    DefectOverlay overlay;
    overlay.setRect(QRectF(QPointF(60, 60), QPointF(220, 170)));
    overlay.label = QStringLiteral("未熔合");
    fixture.canvas.setDefectOverlays({overlay});
    fixture.hover(QPointF(140, 115));
    fixture.canvas.grab().save(QStringLiteral("canvas_handles.png"));

    fixture.canvas.zoomBy(4.0);
    QCOMPARE(fixture.canvas.hoveredOverlay(), 0);
    fixture.canvas.grab().save(QStringLiteral("canvas_handles_zoomed.png"));
}


void DrGuiTest::gradeComboKeepsStoredValueStable() {
    using weld::DefectPanel;
    using weld::allGrades;
    using weld::kGradePass;
    using weld::kGradeRepair;
    using weld::kGradeScrap;
    using weld::kGradePending;
    for (const QString& stored : allGrades()) {
        QVERIFY2(!DefectPanel::gradeDisplayName(stored).isEmpty(),
                 qPrintable(QStringLiteral("等级 %1 没有显示名").arg(stored)));
    }
    QCOMPARE(kGradePass, QStringLiteral("合格"));
    QCOMPARE(kGradeRepair, QStringLiteral("返修"));
    QCOMPARE(kGradeScrap, QStringLiteral("报废"));
    QCOMPARE(kGradePending, QStringLiteral("待定"));

    QCOMPARE(DefectPanel::gradeDisplayName(QStringLiteral("自定义等级")),
             QStringLiteral("自定义等级"));
}

namespace {

// 在图像坐标 imagePos 处点一下（按下 + 松开）
void clickCanvas(ImageCanvas& canvas, const QPointF& imagePos,
                 Qt::MouseButton button = Qt::LeftButton) {
    const QPointF view = canvas.mapFromScene(imagePos);
    QMouseEvent press(QEvent::MouseButtonPress, view, view, view, button, button,
                      Qt::NoModifier);
    QApplication::sendEvent(canvas.viewport(), &press);
    QMouseEvent release(QEvent::MouseButtonRelease, view, view, view, button, Qt::NoButton,
                        Qt::NoModifier);
    QApplication::sendEvent(canvas.viewport(), &release);
}

}


void DrGuiTest::measureToolAddsLineBetweenTwoClicks() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(400, 300));
    canvas.resize(600, 500);
    canvas.fitToView();
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    QSignalSpy added(&canvas, &ImageCanvas::measurementAdded);
    canvas.setMeasureEnabled(true);
    QVERIFY(canvas.isMeasureEnabled());
    QCOMPARE(canvas.measurementCount(), 0);

    clickCanvas(canvas, QPointF(100, 100));
    QCOMPARE(canvas.measurementCount(), 0);
    clickCanvas(canvas, QPointF(200, 100));
    QCOMPARE(canvas.measurementCount(), 1);
    QCOMPARE(added.count(), 1);
    QVERIFY2(std::abs(added.first().at(0).toDouble() - 100.0) < 0.5,
             qPrintable(QStringLiteral("量到 %1 像素，应为 100")
                            .arg(added.first().at(0).toDouble())));

    clickCanvas(canvas, QPointF(100, 150));
    clickCanvas(canvas, QPointF(100, 200));
    QCOMPARE(canvas.measurementCount(), 2);
}

void DrGuiTest::measureToolEscCancelsInProgress() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(400, 300));
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    canvas.setMeasureEnabled(true);
    clickCanvas(canvas, QPointF(100, 100));
    QCOMPARE(canvas.measurementCount(), 0);

    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(&canvas, &escape);

    clickCanvas(canvas, QPointF(200, 100));
    QCOMPARE(canvas.measurementCount(), 0);
    clickCanvas(canvas, QPointF(300, 100));
    QCOMPARE(canvas.measurementCount(), 1);
}

void DrGuiTest::measureToolRightClickClears() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(400, 300));
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    canvas.setMeasureEnabled(true);
    clickCanvas(canvas, QPointF(100, 100));
    clickCanvas(canvas, QPointF(200, 100));
    QCOMPARE(canvas.measurementCount(), 1);

    clickCanvas(canvas, QPointF(150, 150), Qt::RightButton);
    QCOMPARE(canvas.measurementCount(), 0);
}

void DrGuiTest::measurementsClearOnImageChange() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(400, 300));
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    canvas.setMeasureEnabled(true);
    clickCanvas(canvas, QPointF(100, 100));
    clickCanvas(canvas, QPointF(200, 100));
    QCOMPARE(canvas.measurementCount(), 1);

    canvas.setImage(makeTestImage(400, 300));
    QCOMPARE(canvas.measurementCount(), 0);

    clickCanvas(canvas, QPointF(100, 100));
    clickCanvas(canvas, QPointF(200, 100));
    QCOMPARE(canvas.measurementCount(), 1);
    canvas.rotateQuarter(1);
    QCOMPARE(canvas.measurementCount(), 0);
}

void DrGuiTest::measurementsAreUndoable() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(400, 300));
    canvas.resize(600, 500);
    canvas.fitToView();
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    QUndoStack stack;
    canvas.setUndoStack(&stack);
    canvas.setMeasureEnabled(true);
    QVERIFY(!stack.canUndo());

    clickCanvas(canvas, QPointF(100, 100));
    clickCanvas(canvas, QPointF(200, 100));
    QCOMPARE(canvas.measurementCount(), 1);
    QVERIFY(stack.canUndo());

    stack.undo();
    QCOMPARE(canvas.measurementCount(), 0);
    stack.redo();
    QCOMPARE(canvas.measurementCount(), 1);

    canvas.clearMeasurements();
    QCOMPARE(canvas.measurementCount(), 0);
    stack.undo();
    QCOMPARE(canvas.measurementCount(), 1);
}


// 每个 Glyph 都必须画出看得见的像素
void DrGuiTest::everyGlyphRendersSomething() {
    const QColor color(0xD4, 0xD4, 0xD4);
    const QVector<IconFactory::Glyph> glyphs = {
        IconFactory::Glyph::kFit,
        IconFactory::Glyph::kReset,
        IconFactory::Glyph::kContrastUp,
        IconFactory::Glyph::kContrastDown,
        IconFactory::Glyph::kInvert,
        IconFactory::Glyph::kMirrorHorizontal,
        IconFactory::Glyph::kRotateCcw,
        IconFactory::Glyph::kRotateCw,
        IconFactory::Glyph::kTags,
        IconFactory::Glyph::kExportImage,
        IconFactory::Glyph::kPan,
        IconFactory::Glyph::kDrawBox,
        IconFactory::Glyph::kRuler,
    };
    QCOMPARE(glyphs.size(), 13);

    for (IconFactory::Glyph glyph : glyphs) {
        for (int size : {16, 24, 32}) {
            const QPixmap pixmap = IconFactory::render(glyph, size, color);
            QVERIFY2(!pixmap.isNull(), "render() 返回了空 pixmap");
            QCOMPARE(pixmap.size(), QSize(size, size));

            const QImage image = pixmap.toImage();
            int painted = 0;
            for (int y = 0; y < image.height(); ++y) {
                for (int x = 0; x < image.width(); ++x) {
                    if (qAlpha(image.pixel(x, y)) > 8) ++painted;
                }
            }
            QVERIFY2(painted > 12,
                     qPrintable(QStringLiteral("尺寸 %1 下画出的像素只有 %2 个 —— "
                                               "该字形几乎等于空白")
                                    .arg(size)
                                    .arg(painted)));
        }
    }
}

// 字形之间必须能区分开 —— 图标的意义就在于「不用看提示也知道是什么」
void DrGuiTest::glyphsAreDistinct() {
    const QColor color(0xD4, 0xD4, 0xD4);
    QSet<QByteArray> fingerprints;

    const QVector<IconFactory::Glyph> glyphs = {
        IconFactory::Glyph::kFit,        IconFactory::Glyph::kReset,
        IconFactory::Glyph::kContrastUp, IconFactory::Glyph::kContrastDown,
        IconFactory::Glyph::kInvert,     IconFactory::Glyph::kMirrorHorizontal,
        IconFactory::Glyph::kRotateCcw,  IconFactory::Glyph::kRotateCw,
        IconFactory::Glyph::kTags,       IconFactory::Glyph::kExportImage,
        IconFactory::Glyph::kPan,        IconFactory::Glyph::kDrawBox,
        IconFactory::Glyph::kRuler,
    };
    for (IconFactory::Glyph glyph : glyphs) {
        const QImage image = IconFactory::render(glyph, 24, color).toImage();
        fingerprints.insert(QByteArray(reinterpret_cast<const char*>(image.constBits()),
                                       int(image.sizeInBytes())));
    }
    QVERIFY2(fingerprints.size() >= 10,
             qPrintable(QStringLiteral("13 个字形只有 %1 种图像 —— 有动作在共用图标")
                            .arg(fingerprints.size())));
}

// 图标颜色必须来自调用方传进来的颜色，而不是写死的常量
void DrGuiTest::iconIsThemedNotHardcoded() {
    const QImage dark = IconFactory::render(IconFactory::Glyph::kPan, 24,
                                            QColor(0xD4, 0xD4, 0xD4)).toImage();
    const QImage light = IconFactory::render(IconFactory::Glyph::kPan, 24,
                                             QColor(0x1E, 0x1E, 0x1E)).toImage();
    QVERIFY2(dark != light, "换颜色后图标没有变化 —— 说明颜色被写死了");

    const QIcon icon = IconFactory::make(IconFactory::Glyph::kReset, QColor(0xD4, 0xD4, 0xD4));
    const QImage normal = icon.pixmap(24, 24, QIcon::Normal).toImage();
    const QImage disabled = icon.pixmap(24, 24, QIcon::Disabled).toImage();
    QVERIFY2(normal != disabled, "Disabled 状态与 Normal 一样 —— 看不出按钮被禁用");

    const auto meanAlpha = [](const QImage& image) {
        double sum = 0.0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) sum += qAlpha(image.pixel(x, y));
        }
        return sum / (image.width() * image.height());
    };
    QVERIFY2(meanAlpha(disabled) < meanAlpha(normal) * 0.7,
             "Disabled 图标的不透明度没有明显下降");
}

QTEST_MAIN(DrGuiTest)
#include "tst_dr_gui.moc"
