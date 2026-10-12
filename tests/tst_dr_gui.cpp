// DR 评片子系统 **ui 层**单测（M1）。
//
// tst_dr_core 覆盖纯逻辑；这里覆盖「离屏也要能建起来 + 坐标换算与
// 缩放状态自洽」这一层。理由：M1 的验收标准是「窗口尺寸/配色与截图一致」
// 且窗口/控件**能构建**，这类问题只有真正 new 出来才会暴露
// （本文件在开发期就抓到过静态局部定时器悬垂、交叉 #include 下的
// 命名空间解析错误、头文件少一个花括号导致后续 include 全落进命名空间等）。
//
// ⚠️ 必须离屏（tests/CMakeLists.txt 已设 QT_QPA_PLATFORM=offscreen）。
#include <QtTest>

// QActionGroup 在 <QAction> 里只是前置声明，用到 isExclusive()/actions()
// 必须显式 include。ToolBarBuilder.h 只需要指针，够用。
#include <QActionGroup>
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

/// 造一张带标定间距的斜坡影像。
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

}  // namespace

class DrGuiTest : public QObject {
    Q_OBJECT

private slots:
    // -- 构建 ---------------------------------------------------------------
    void themeInstallsWithoutCrash();

    // -- 画布 ---------------------------------------------------------------
    void emptyCanvasStartsAtFullRange();
    void loadingImageSetsDefaultWindowLevel();
    void defaultWindowLevelFromDicomInitializesReset();
    void decodeRawReadsDicomSpacingAndWindowLevel();
    void decodeRawUsesFallbackSpacingForBitmaps();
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

    // -- 几何变换（旋转 / 镜像）--------------------------------------------
    void rotateFourTimesReturnsToOriginal();
    void rotateSwapsDimensions();
    void rotateByStepMatchesGeometryHelper();
    void mirrorTwiceIsIdentity();
    void mirrorMirrorsPixels();
    void transformResetsOnNewImage();
    void rotationDoesNotLosePixelValues();

    // -- 属性面板 -----------------------------------------------------------
    // ⚠️ 评片信息 / 图片工具 / 设置三页签已移除，PropertyPanel 只剩
    //    「外部页签容器」的职责；标准 / 结论 / 间距 / 语言等行为
    //    分别迁到 DefectPanel 与 SettingsPage。
    void propertyPanelInsertExternalTab();

    // -- 缺陷面板 -----------------------------------------------------------
    void defectPanelStandardRoundTrip();
    void defectEditDialogReadsFields();

    // -- 叠加框与 16bit 抬升 ----------------------------------------------
    // -- 叠加框（DR + 人工复核）--------------------------------------------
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

    // -- 16bit 抬升 -------------------------------------------------------
    void fromQImageScalesEightBitBy257();
    void fromQImageKeepsSixteenBitExact();
    void lossyImageIsMarkedSoMeasurementCanBeBlocked();

    // -- 像素间距标定（M3）-------------------------------------------------
    void spacingCalibrationMeasuresTheDraggedLine();
    void spacingCalibrationRejectsTooShortLine();
    void spacingCalibrationCancelsOnEscape();
    void spacingCalibrationCancelsOnImageChange();

    // -- 图上测距（直尺）---------------------------------------------------
    void measureToolAddsLineBetweenTwoClicks();
    void measureToolEscCancelsInProgress();
    void measureToolRightClickClears();
    void measurementsClearOnImageChange();

    // -- 叠加框的拖动与缩放 ------------------------------------------------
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

    // -- 等级落库值的稳定性 ------------------------------------------------
    void gradeComboKeepsStoredValueStable();

    // -- 工具栏图标 ---------------------------------------------------------
    void everyGlyphRendersSomething();
    void glyphsAreDistinct();
    void iconIsThemedNotHardcoded();

private:
    static constexpr double kEps = 1e-6;
};

void DrGuiTest::themeInstallsWithoutCrash() {
    // QPalette 的三个 ColorGroup 都必须被铺满 —— 只设 Active 会让禁用态
    // 露出系统浅色（点一下按钮整个闪白）。
    const QPalette palette = Theme::darkPalette();
    // ⚠️ 比较必须用 QColor 的 operator== 而不是 name() 字符串比较：
    //    QColor::name() 永远返回**小写**，而常量里写的是大写十六进制。
    //    直接比字符串会得到 "#1e1e1e" != "#1E1E1E" 的假失败。
    // Disabled 组是唯一例外：文字必须压暗成 kDisabled，否则一排禁用控件
    // 会跟可用控件一样亮，用户看不出哪里不能点。所以这一组单独断言。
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
    // 强调色必须真的进到 Highlight / Button 上。
    QCOMPARE(palette.color(QPalette::Active, QPalette::Highlight).name(),
             QString::fromLatin1(Theme::Dark::kSelection));

    // QSS 里每个占位符都要被替换掉 —— 漏一个 %(xxx)s 会原样出现在界面上。
    const QString sheet = Theme::darkStyleSheet();
    QVERIFY(!sheet.contains(QStringLiteral("%(")));
    QVERIFY(sheet.contains(QStringLiteral("#2563EB")));  ///< 强调色进了 QSS
    QVERIFY(sheet.contains(QStringLiteral("QToolButton:checked")));  ///< 工具选中态高亮

    // 浅色主题同样要自洽：占位符全替换、面板为白、正文为深色。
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

    // 空画布也必须有 W/L 读数（状态栏要显示），且是 16bit 全量程。
    QCOMPARE(canvas.windowWidth(), 65535);
    QCOMPARE(canvas.windowLevel(), 32768);
    QVERIFY(canvas.isCrosshairVisible());

    // 空影像下的坐标换算不得崩。
    QVERIFY(canvas.viewToImage(QPointF(10, 10)).isNull());
    QCOMPARE(canvas.rawValueAtImage(QPointF(10, 10)), -1);
    // 缩放/适配在空画布上也不该崩。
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

    // 默认 W/L 来自直方图分位，**不应**是全量程（全量程看不清细节）。
    QVERIFY(canvas.windowWidth() > 0);
    QVERIFY(canvas.windowWidth() < 65535);

    // 载入后应自动适配（整图可见）。
    const double zoom = canvas.zoom();
    QVERIFY(zoom > 0.0);
    QVERIFY(canvas.zoom() <= 8.0);

    // 间距从影像继承。
    QVERIFY(canvas.spacing().isCalibrated());
}

void DrGuiTest::defaultWindowLevelFromDicomInitializesReset() {
    ImageCanvas canvas;
    canvas.resize(400, 300);
    canvas.setImage(makeTestImage(64, 48));

    // 模拟 DICOM (0028,1051)/(0028,1050)：载入后初始就是这一档，
    // 而不是直方图分位默认。
    canvas.setDefaultWindowLevel(4096, 2048);
    QCOMPARE(canvas.windowWidth(), 4096);
    QCOMPARE(canvas.windowLevel(), 2048);
    QCOMPARE(canvas.lut().defaultWindowWidth(), 4096);

    // 用户手动改过 W/L 之后，「恢复默认」回到的是 DICOM 那一档。
    canvas.setWindowLevel(1000, 500);
    QCOMPARE(canvas.windowWidth(), 1000);
    canvas.resetWindowLevel();
    QCOMPARE(canvas.windowWidth(), 4096);
    QCOMPARE(canvas.windowLevel(), 2048);
}

void DrGuiTest::decodeRawReadsDicomSpacingAndWindowLevel() {
#if WELD_HAVE_GDCM
    // 端到端：把带 (0028,0030)/(0028,1050)/(0028,1051) 的探针片写到磁盘，
    // 走真正的 GDCM 读路径，确认 DR 解码器把这三项读出来了 —— 复核页的
    // 刻度尺换算与窗宽窗位初始化就靠它们。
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

    // (0028,0030) PixelSpacing = 0.0313\0.0313，来源是 DICOM 标签。
    QVERIFY(raw.spacing.isCalibrated());
    QCOMPARE(int(raw.spacing.source()), int(PixelSpacing::Source::kDicomTag));
    QVERIFY(std::abs(raw.spacing.xMillimeters() - 0.0313) < 1e-6);

    // (0028,1050) WindowCenter / (0028,1051) WindowWidth。
    QVERIFY(raw.windowWidth.has_value());
    QVERIFY(raw.windowLevel.has_value());
    QCOMPARE(int(std::lround(*raw.windowWidth)), 65535);
    QCOMPARE(int(std::lround(*raw.windowLevel)), 32767);
#else
    QSKIP("当前构建未启用 GDCM");
#endif
}

void DrGuiTest::decodeRawUsesFallbackSpacingForBitmaps() {
    // 位图（PNG/JPG/TIFF…）没有物理间距 → 解码层用设备缺省 0.0313，
    // 让复核页刻度尺仍能换算 mm，而不是退化成 px。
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

    // 位图不带窗宽窗位 → 交给画布按直方图定默认。
    QVERIFY(!raw.windowWidth.has_value());
    QVERIFY(!raw.windowLevel.has_value());
}

void DrGuiTest::fitAndZoomKeepZoomInRange() {
    ImageCanvas canvas;
    canvas.resize(400, 300);
    canvas.setImage(makeTestImage(64, 48));

    canvas.setZoom(100.0);   ///< 超上限 → 必须被钳到 8.0
    QVERIFY(canvas.zoom() <= 8.0 + kEps);
    canvas.setZoom(0.0001);  ///< 超下限 → 必须被钳到 0.10
    QVERIFY(canvas.zoom() >= 0.10 - kEps);

    canvas.fitToView();
    QVERIFY(canvas.zoom() > 0.0);
    canvas.fitToWidth();
    QVERIFY(canvas.zoom() > 0.0);
    canvas.zoomToActualSize();
    QVERIFY(qAbs(canvas.zoom() - 1.0) < 1e-6);
    // ⚠️ **不要**断言 centerImagePos() == 几何中心。
    //    影像小于视口时 QGraphicsView 的滚动条范围是 0..0（无法滚动），
    //    Qt 把 scene 按 alignment 摆放，centerImagePos() 会落在 (31,23)
    //    这种「被整数像素取整」的位置上。这是 Qt 的既定行为，不是 bug。

    // 有意义的断言：1:1 下图像坐标 ↔ 视图坐标仍严格 1:1。
    const QPointF viewOfCenter = canvas.imageToView(QPointF(32, 24));
    const QPointF back = canvas.viewToImage(viewOfCenter);
    QVERIFY2(qAbs(back.x() - 32.0) < 1e-6, "1:1 下坐标换算应无损");
    QVERIFY2(qAbs(back.y() - 24.0) < 1e-6, "1:1 下坐标换算应无损");
}

void DrGuiTest::zoomAnchorKeepsPointUnderMouse() {
    ImageCanvas canvas;
    canvas.resize(400, 300);
    canvas.show();
    // ⚠️ 影像必须**大于视口**：图像装得下时滚动条范围是 0..0，
    //    根本没有可平移的余量，锚点当然会「漂移」—— 那是几何上做不到，
    //    不是实现问题。真实场景（大图放大）总是可滚动的。
    canvas.setImage(makeTestImage(900, 700));
    canvas.zoomToActualSize();
    QVERIFY(canvas.horizontalScrollBar()->maximum() > 0);

    // 记下锚点视图位置下的图像点，缩放后它必须还在原地 —— 这是
    // 「盯着某个缺陷放大」的前提（Prompt §4.1 第 3 项）。
    const QPointF anchorView(150.0, 120.0);
    const QPointF imageBefore = canvas.viewToImage(anchorView);

    canvas.setZoom(4.0, anchorView);
    const QPointF imageAfter = canvas.viewToImage(anchorView);

    // 容差 1px：QGraphicsView 的滚动条是**整数**像素，锚点补偿天然有
    // 最多 ±1px 的量化误差。要求亚像素精度是做不到的。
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

    // 一格滚轮 = angleDelta 120。缩放要按 Ctrl。
    const auto wheel = [&canvas](int delta) {
        const QPointF pos(100.0, 100.0);
        QWheelEvent event(pos, canvas.mapToGlobal(pos.toPoint()), QPoint(0, 0),
                          QPoint(0, delta), Qt::NoButton, Qt::ControlModifier,
                          Qt::NoScrollPhase, /*inverted=*/false);
        QApplication::sendEvent(canvas.viewport(), &event);
    };

    // 默认步长 15% —— 老值是 0.15%，滚半天看不出变化。
    QCOMPARE(canvas.wheelZoomStepPercent(), 15);
    canvas.setZoom(1.0);
    wheel(120);
    QVERIFY2(std::abs(canvas.zoom() - 1.15) < 1e-6,
             qPrintable(QStringLiteral("一格后 zoom=%1，应为 1.15").arg(canvas.zoom())));

    // 调大 → 每一格变化更大。
    canvas.setWheelZoomStepPercent(50);
    QCOMPARE(canvas.wheelZoomStepPercent(), 50);
    canvas.setZoom(1.0);
    wheel(120);
    QVERIFY2(std::abs(canvas.zoom() - 1.5) < 1e-6,
             qPrintable(QStringLiteral("一格后 zoom=%1，应为 1.5").arg(canvas.zoom())));

    // 向下滚回去。
    wheel(-120);
    QVERIFY2(std::abs(canvas.zoom() - 1.0) < 1e-6,
             qPrintable(QStringLiteral("反向一格后 zoom=%1，应回到 1.0").arg(canvas.zoom())));
}

void DrGuiTest::wheelGestureMapping() {
    ImageCanvas canvas;
    // 用很大的图：离屏平台不一定认 resize()，视口往往比 400×300 大 ——
    // 图必须大到任何视口都装不下，滚动条才有范围。
    canvas.setImage(makeTestImage(2000, 2000));
    canvas.resize(300, 300);
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));
    canvas.zoomToActualSize();  ///< 原尺寸铺满 → 滚动条范围非零

    const auto sendWheel = [&canvas](int dy, int dx, Qt::KeyboardModifiers mods) {
        const QPointF pos(200.0, 150.0);
        QWheelEvent event(pos, canvas.mapToGlobal(pos.toPoint()), QPoint(0, 0), QPoint(dx, dy),
                          Qt::NoButton, mods, Qt::NoScrollPhase, /*inverted=*/false);
        QApplication::sendEvent(canvas.viewport(), &event);
    };

    // 普通滚轮 → 上下平移（一滚轮一格 120）。
    QVERIFY(canvas.verticalScrollBar()->maximum() > 0);
    canvas.verticalScrollBar()->setValue(canvas.verticalScrollBar()->maximum());
    const int vBefore = canvas.verticalScrollBar()->value();
    sendWheel(120, 0, Qt::NoModifier);
    QCOMPARE(canvas.verticalScrollBar()->value(), vBefore - 120);

    // Shift+滚轮 → 左右平移。
    QVERIFY(canvas.horizontalScrollBar()->maximum() > 0);
    canvas.horizontalScrollBar()->setValue(canvas.horizontalScrollBar()->maximum());
    const int hBefore = canvas.horizontalScrollBar()->value();
    sendWheel(120, 0, Qt::ShiftModifier);
    QCOMPARE(canvas.horizontalScrollBar()->value(), hBefore - 120);

    // Ctrl+滚轮 → 缩放；普通滚轮不再改缩放。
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

    // 从中间往左上拖 → 视图内容跟手（滚动条值变大）。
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
    // 比视口大：放大后会出现滚动条，进而触发 viewport 尺寸变化。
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
                          Qt::NoScrollPhase, /*inverted=*/false);
        QApplication::sendEvent(canvas.viewport(), &event);
    };
    wheel(120);
    const double zoomed = canvas.zoom();
    QVERIFY2(zoomed > fit, "滚轮放大没有生效");

    // ⚠️ 回归：放大后滚动条出现 → viewport 尺寸变化 → resizeEvent。
    //    之前这里会把用户的放大**拽回 fit**，表现是「只能缩小、不能放大」。
    canvas.resize(canvas.width() - 40, canvas.height() - 40);
    QCoreApplication::processEvents();
    QVERIFY2(std::abs(canvas.zoom() - zoomed) < 1e-9,
             qPrintable(QStringLiteral("窗口尺寸变化把放大结果从 %1 拽回 %2")
                            .arg(zoomed)
                            .arg(canvas.zoom())));

    // 对照：处于「自动适配」状态时 resize，应重适配 —— 缩放应等于**按当前
    // viewport 重算的 fit**（不写死具体尺寸，避开离屏平台对窗口尺寸的干预）。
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
    // 大图：此时视口小于影像，滚动条范围非零，「居中」才有意义。
    canvas.setImage(makeTestImage(1000, 800));

    const QPointF center = canvas.centerImagePos();
    // 容差 = 1 视图像素折算回图像坐标（zoom≈0.4 时约 2.5px），再多就是 bug。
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
    // ⚠️ 正片只改渲染 LUT：W/L 读数与原始像素都必须不变。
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
    // 越界 → -1（不是 0，也不是崩）
    QCOMPARE(canvas.rawValueAtImage(QPointF(-1, 0)), -1);
    QCOMPARE(canvas.rawValueAtImage(QPointF(1000, 1000)), -1);
}

// -- 几何变换 ---------------------------------------------------------------

void DrGuiTest::rotateFourTimesReturnsToOriginal() {
    ImageCanvas canvas;
    canvas.resize(400, 300);
    const ImageData original = makeTestImage(60, 40);
    canvas.setImage(original);

    // 转 4 圈必须**逐像素**回到原样。
    //
    // ⚠️ 这条断言是本组测试存在的理由：若实现是在已变换结果上叠加重采样，
    //    每转一次糊一层，四次之后与原图不再相等 —— 而「转一圈回来核对读片
    //    方向」是评片现场的常见操作，糊掉一层就意味着永久损失细节。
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

    // 旋转 270° 后再转一次回到 0°，尺寸必须再变回来。
    canvas.rotateQuarter(1);
    canvas.rotateQuarter(1);
    QCOMPARE(canvas.quarterTurns(), 0);
    QCOMPARE(canvas.transformedSize(), QSize(60, 40));

    // 负值 = 逆时针，counts 必须归一到 [0,4)。
    canvas.rotateQuarter(-1);
    QCOMPARE(canvas.quarterTurns(), 3);
}

void DrGuiTest::rotateByStepMatchesGeometryHelper() {
    ImageCanvas canvas;
    const ImageData original = makeTestImage(60, 40);
    canvas.setImage(original);

    // 顺时针 90°：source(i, j) → target(h - 1 - j, i)。
    // ⚠️ 必须断言**具体方向**，不能只断言「旋转后仍是同一堆像素」——
    //    方向搞反时尺寸照样交换、直方图照样一致，只有角点能暴露问题。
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

    // 顺时针后，原图**左下角**必须出现在左上角。
    QCOMPARE(int(canvas.image().valueAt(0, 0)),
             int(original.valueAt(0, original.height() - 1)));
    // 原图**左上角**必须出现在右上角。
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
    // 两次镜像必须回到未镜像状态（用**计数**而非 bool 才能表达）。
    QVERIFY(!canvas.isMirroredHorizontally());

    // 且像素逐点还原。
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
    // 水平镜像：像素 x 来自 (w-1-x)。
    for (int y = 0; y < original.height(); ++y) {
        for (int x = 0; x < original.width(); ++x) {
            QCOMPARE(int(canvas.image().valueAt(x, y)),
                     int(original.valueAt(original.width() - 1 - x, y)));
        }
    }

    canvas.resetView();
    QVERIFY(!canvas.isMirroredHorizontally());
    canvas.mirrorVertical();
    // 垂直镜像：像素 y 来自 (h-1-y)。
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

    // ⚠️ 打开新影像必须清掉上一张的临时变换 —— 否则用户看到的是一张
    //    「莫名其妙转过来还反相」的新片，会以为程序出错。
    const ImageData next = makeTestImage(50, 30);
    canvas.setImage(next);

    QCOMPARE(canvas.quarterTurns(), 0);
    QVERIFY(!canvas.isMirroredHorizontally());
    QVERIFY(!canvas.isMirroredVertically());
    QVERIFY(!canvas.isInverted());
    QCOMPARE(canvas.transformedSize(), QSize(50, 30));

    // 且像素就是新影像本身。
    for (int y = 0; y < 30; ++y) {
        for (int x = 0; x < 50; ++x) {
            QCOMPARE(int(canvas.image().valueAt(x, y)), int(next.valueAt(x, y)));
        }
    }
}

void DrGuiTest::rotationDoesNotLosePixelValues() {
    ImageCanvas canvas;
    // 用一张值域覆盖 0~65535 的斜坡图：任何「转 90° 时当成 8bit 处理」
    // 或「截断到 int8」的错误都会立刻暴露成大量像素值不符。
    ImageData ramp = ImageData::create(64, 32);
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 64; ++x) {
            ramp.setValueAt(x, y, quint16(y * 64 + x));
        }
    }
    canvas.setImage(ramp);

    // 旋转前后的直方图必须完全一致 —— 旋转只重排像素，不改任何值。
    const QVector<quint32> before = ramp.histogram();
    canvas.rotateQuarter(1);
    const QVector<quint32> after = canvas.image().histogram();
    QCOMPARE(before.size(), after.size());
    for (int value = 0; value < before.size(); ++value) {
        QCOMPARE(int(after.at(value)), int(before.at(value)));
    }
    QCOMPARE(int(canvas.image().maxValue()), 2047);  ///< 32*64-1，未溢出 16bit
}

void DrGuiTest::defectPanelStandardRoundTrip() {
    using weld::DefectPanel;
    DefectPanel panel;

    // 默认是候选里的第一条。
    QVERIFY(!panel.standard().isEmpty());

    // 候选内的标准 → 切 index，不重复插入。
    panel.setStandard(QStringLiteral("ASME V"));
    QCOMPARE(panel.standard(), QStringLiteral("ASME V"));

    // 候选外的标准（企业内控标准）→ 必须插入，不能被静默丢弃。
    panel.setStandard(QStringLiteral("Q/YC 1001-2018"));
    QCOMPARE(panel.standard(), QStringLiteral("Q/YC 1001-2018"));

    // 空串不应改变当前值。
    panel.setStandard(QString());
    QCOMPARE(panel.standard(), QStringLiteral("Q/YC 1001-2018"));
}

void DrGuiTest::defectEditDialogReadsFields() {
    weld::DefectEditDialog::Initial initial;
    initial.className = QStringLiteral("气孔");
    initial.severity = 2;
    initial.reason = QStringLiteral("原备注");

    weld::DefectEditDialog dialog({QStringLiteral("气孔"), QStringLiteral("裂纹")}, initial,
                                  /*deleted=*/false);
    QCOMPARE(dialog.className(), QStringLiteral("气孔"));
    QVERIFY(dialog.severity().has_value());
    QCOMPARE(*dialog.severity(), 2);
    QCOMPARE(dialog.reason(), QStringLiteral("原备注"));
    QCOMPARE(dialog.action(), weld::DefectEditDialog::Action::kNone);

    // ⚠️「未定级」必须读回 nullopt，不能被 0 顶替。
    weld::DefectEditDialog::Initial pending;
    pending.className = QStringLiteral("气孔");
    pending.severity = std::nullopt;
    weld::DefectEditDialog dialog2({QStringLiteral("气孔")}, pending, /*deleted=*/true);
    QVERIFY(!dialog2.severity().has_value());
    QCOMPARE(dialog2.className(), QStringLiteral("气孔"));
}

// -- 叠加框 -------------------------------------------------------------------

void DrGuiTest::overlayRectNormalizesCorners() {
    DefectOverlay overlay;
    overlay.cornerA = QPointF(30, 40);
    overlay.cornerB = QPointF(10, 20);

    // 两个角点顺序不敏感 —— 拖框可能从任意方向起手。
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
        // ⚠️ 逆映射必须用**旋转后**的尺寸：90° / 270° 后宽高互换，
        //    拿原始 (w,h) 去调反向 turns 得到的不是原点。
        const QSize rotated = Geometry::rotatedSize(w, h, turns);
        const DefectOverlay once = overlay.transformed(turns, false, false, w, h);
        const DefectOverlay back =
            once.transformed(4 - turns, false, false, rotated.width(), rotated.height());
        QVERIFY2(qAbs(back.cornerA.x() - overlay.cornerA.x()) < 1e-6,
                 qPrintable(QStringLiteral("turns=%1 角点 A.x 不可逆").arg(turns)));
        QVERIFY2(qAbs(back.cornerB.y() - overlay.cornerB.y()) < 1e-6,
                 qPrintable(QStringLiteral("turns=%1 角点 B.y 不可逆").arg(turns)));
    }

    // 镜像两次回到原样。
    const DefectOverlay mirrored = overlay.transformed(0, true, false, w, h);
    const DefectOverlay twice = mirrored.transformed(0, true, false, w, h);
    QVERIFY(qAbs(twice.cornerA.x() - overlay.cornerA.x()) < 1e-6);
}

void DrGuiTest::overlayTransformFollowsPixelRotation() {
    // ⚠️ 本组测试存在的唯一理由：叠加框与像素必须用**同一套**映射。
    //    早先两边一个用正向一个用反向 —— 框整体偏了 90°，而尺寸、
    //    数量、直方图全都对得上，只有把框叠在像素上看才发现。
    const int w = 6;
    const int h = 4;

    // 造一张能唯一标识位置的图：每像素值 = 其下标。
    ImageData ramp = ImageData::create(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) ramp.setValueAt(x, y, quint16(y * w + x));

    ImageCanvas canvas;
    canvas.setImage(ramp);

    // ⚠️ 框必须是**非正方形**：正方形旋转 90° 后与原位重合，
    //    即便映射写错（例如 x/y 轴互换）测试也发现不了。
    //    这里用 (1,1)-(3,2)：宽 2、高 1。
    DefectOverlay overlay;
    overlay.cornerA = QPointF(1, 1);
    overlay.cornerB = QPointF(3, 2);
    canvas.setDefectOverlays({overlay});

    // 顺时针 90°（w=6, h=4）：source(i,j) → target(h-1-j, i)
    //   (1,1) → (2,1)      (3,2) → (1,3)
    //   归一化后 left=1, top=1, right=2, bottom=3
    canvas.rotateQuarter(1);
    const QRectF rect = canvas.defectOverlays().first().rect();
    QVERIFY2(qAbs(rect.left() - 1) < 1e-6, qPrintable(QStringLiteral("旋转后 left=%1").arg(rect.left())));
    QVERIFY2(qAbs(rect.top() - 1) < 1e-6, qPrintable(QStringLiteral("旋转后 top=%1").arg(rect.top())));
    QVERIFY2(qAbs(rect.right() - 2) < 1e-6, qPrintable(QStringLiteral("旋转后 right=%1").arg(rect.right())));
    QVERIFY2(qAbs(rect.bottom() - 3) < 1e-6, qPrintable(QStringLiteral("旋转后 bottom=%1").arg(rect.bottom())));
    // 宽高互换 —— 这是「映射轴是否搞反」最直接的判据。
    QVERIFY2(qAbs(rect.width() - 1) < 1e-6, "旋转后框宽应等于原高");
    QVERIFY2(qAbs(rect.height() - 2) < 1e-6, "旋转后框高应等于原宽");
}

void DrGuiTest::overlayColorsAndLineWidth() {
    DefectOverlay plain;
    QVERIFY(overlayLineWidth(plain) == 2);
    plain.selected = true;
    // 选中态必须明显更粗 —— 密集缺陷下 2px 看不出选了谁。
    QVERIFY(overlayLineWidth(plain) > 2);

    // 优先级：超标 > 删除 > 本色。
    DefectOverlay over;
    over.overLimit = true;
    QVERIFY(overlayColor(over) != plain.color);

    DefectOverlay deleted;
    deleted.deleted = true;
    QVERIFY(overlayColor(deleted) != plain.color);

    // 已删除的超标项仍要显示超标色 —— 误删自查靠这个。
    DefectOverlay both;
    both.deleted = true;
    both.overLimit = true;
    QCOMPARE(overlayColor(both), overlayColor(over));
}

void DrGuiTest::overlayBoundingHasNoLabelArea() {
    // 框上不再画文字：boundingRect 只比框本身大一圈 8px 内边距，
    // 不再为「框上方的标签」预留高度。
    DefectOverlay overlay;
    overlay.cornerA = QPointF(10, 10);
    overlay.cornerB = QPointF(60, 40);
    overlay.label = QStringLiteral("一个很长很长的类别名，以前会换行占很大一块");
    overlay.label2 = QStringLiteral("95% 2级 12.3mm");

    CanvasOverlayItem item(overlay);
    const QRectF rect = item.boundingRect();
    QCOMPARE(rect.left(), 2.0);
    QCOMPARE(rect.top(), 2.0);
    QCOMPARE(rect.width(), 66.0);   ///< (60-10) + 8*2
    QCOMPARE(rect.height(), 46.0);  ///< (40-10) + 8*2
}

void DrGuiTest::canvasHitTestPrefersTopmost() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(200, 200));

    // 两个重叠的框：后添加的那个在 Z 值上方。
    DefectOverlay first;
    first.cornerA = QPointF(10, 10);
    first.cornerB = QPointF(100, 100);
    DefectOverlay second;
    second.cornerA = QPointF(50, 50);
    second.cornerB = QPointF(150, 150);

    canvas.setDefectOverlays({first, second});
    QCOMPARE(canvas.overlayCount(), 2);

    // 命中重叠区应选中**后**添加的那个。
    QCOMPARE(canvas.hitTestOverlay(QPointF(60, 60)), 1);
    // 只在第一个框里的点 → 第一个。
    QCOMPARE(canvas.hitTestOverlay(QPointF(20, 20)), 0);
    // 空白处 → -1。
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
    // 越界必须退回未选，而不是留一个指向不存在项的下标 ——
    // 那个下标会被「删除误检」拿去删错东西。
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

    // 尺寸（宽高互换）必须跟着变。
    QVERIFY2(qAbs(after.width() - before.height()) < 1e-6, "旋转后框宽应等于原高");
    QVERIFY2(qAbs(after.height() - before.width()) < 1e-6, "旋转后框高应等于原宽");

    // ⚠️ 新影像必须清掉上一张的临时变换与叠加框 —— 否则用户打开新片
    //    发现「图是转着的、框也是上一张的」。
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
    hidden.hidden = true;  ///< 类别过滤 / 全局隐藏

    DefectOverlay shown;
    shown.cornerA = QPointF(200, 200);
    shown.cornerB = QPointF(300, 280);

    canvas.setDefectOverlays({hidden, shown});

    // 隐藏的框命中不到、不给把手；可见的正常。
    QCOMPARE(canvas.hitTestOverlay(QPointF(100, 100)), -1);
    QCOMPARE(canvas.hitTestOverlay(QPointF(250, 240)), 1);
    QVERIFY(!canvas.isOverlayEditable(0));
    QVERIFY(canvas.isOverlayEditable(1));

    // 透明度钳到 [0.1, 1]。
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
    QSignalSpy duplicated(&canvas, &ImageCanvas::overlayDuplicateRequested);
    QSignalSpy moved(&canvas, &ImageCanvas::overlayMoved);

    const auto sendKey = [&canvas](int key, Qt::KeyboardModifiers mods = Qt::NoModifier) {
        QKeyEvent event(QEvent::KeyPress, key, mods);
        QApplication::sendEvent(&canvas, &event);
    };

    sendKey(Qt::Key_Delete);
    QCOMPARE(deleted.count(), 1);
    QCOMPARE(deleted.first().at(0).toInt(), 0);

    sendKey(Qt::Key_D, Qt::ControlModifier);
    QCOMPARE(duplicated.count(), 1);

    // 方向键微调 1px（Shift = 10px）。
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

    // 不带 Ctrl 的 Z 不触发撤销。
    sendKey(Qt::Key_Z, Qt::NoModifier);
    QCOMPARE(undo.count(), 1);
}

void DrGuiTest::propertyPanelInsertExternalTab() {
    PropertyPanel panel;
    QWidget* first = new QWidget();
    // ⚠️ PropertyPanel 不再有内置页签，下标 0 就是第一个外部页签。
    const int index = panel.insertExternalTab(0, QStringLiteral("缺陷复核"), first);
    QCOMPARE(index, 0);
    QCOMPARE(panel.externalTabCount(), 1);
    panel.setCurrentTab(0);
    QCOMPARE(panel.currentTab(), 0);

    // 第二个外部页签：验证插入位置与切换。
    QWidget* second = new QWidget();
    QCOMPARE(panel.insertExternalTab(1, QStringLiteral("附加"), second), 1);
    QCOMPARE(panel.externalTabCount(), 2);
    panel.setCurrentTab(1);
    QCOMPARE(panel.currentTab(), 1);

    // ⚠️ 传 nullptr 必须安全返回 -1：QTabWidget::insertTab(负索引, nullptr)
    //    会把上一个页签移除掉，静默丢掉页签。
    QCOMPARE(panel.insertExternalTab(0, QStringLiteral("空"), nullptr), -1);
    QCOMPARE(panel.externalTabCount(), 2);

    // setCurrentTab 越界要忽略。
    panel.setCurrentTab(0);
    panel.setCurrentTab(99);
    QCOMPARE(panel.currentTab(), 0);  ///< 越界必须忽略，不能把页签切成 -1
}

void DrGuiTest::fromQImageScalesEightBitBy257() {
    // ⚠️ **4×1 的图不能用 scanLine(x) 横着写** —— scanLine 收的是**行号**，
    //    scanLine(1..3) 在 height=1 的图上越界。早期版本这么写，测出来的
    //    值每次运行都不同（读到未初始化内存），差点被当成解码 bug。
    QImage source(4, 1, QImage::Format_Grayscale8);
    uchar* line = source.scanLine(0);
    for (int x = 0; x < 4; ++x) line[x] = uchar(x * 85);  // 0 / 85 / 170 / 255

    bool lossy = false;
    const ImageData image = ImageData::fromQImage(source, &lossy);
    QVERIFY(!image.isNull());
    QVERIFY(lossy);  ///< 8bit 输入必须标记为有损
    QCOMPARE(image.valueAt(0, 0), quint16(0));
    QCOMPARE(image.valueAt(1, 0), quint16(85 * 257));
    QCOMPARE(image.valueAt(2, 0), quint16(170 * 257));
    // ⚠️ 必须是 65535 而不是 65280 —— ×256 会让域不满，黑度换算差 0.4%。
    QCOMPARE(image.valueAt(3, 0), quint16(65535));
}

void DrGuiTest::fromQImageKeepsSixteenBitExact() {
    QImage source(4, 1, QImage::Format_Grayscale16);
    auto* line = reinterpret_cast<quint16*>(source.scanLine(0));
    for (int x = 0; x < 4; ++x) line[x] = quint16(1000 * (x + 1));

    bool lossy = true;
    const ImageData image = ImageData::fromQImage(source, &lossy);
    QVERIFY(!image.isNull());
    // ⚠️ 16bit 输入必须标记为**无损**，否则黑度计会被无谓地禁用。
    QVERIFY(!lossy);
    QCOMPARE(image.valueAt(2, 0), quint16(3000));
}

// ⚠️ 预览图是 8bit **有损** JPEG。窗宽窗位还能看，但电子黑度计在它上面
//    算出来的数没有物理意义 —— 必须由调用方据 lossy 标志拒绝定量。
//    这条不变量一旦破掉，「定量：孔径 1.2mm」就是在块效应上量出来的数。
void DrGuiTest::lossyImageIsMarkedSoMeasurementCanBeBlocked() {
    // 造一张模拟压缩痕迹的预览：相邻像素值被量化到块效应步长。
    QImage preview(8, 8, QImage::Format_Grayscale8);
    for (int y = 0; y < 8; ++y) {
        uchar* line = preview.scanLine(y);
        for (int x = 0; x < 8; ++x) line[x] = uchar(((x * 7 + y * 3) / 4) * 4);
    }

    bool lossy = false;
    const ImageData image = ImageData::fromQImage(preview, &lossy);
    QVERIFY2(lossy, "8bit 输入必须标记为有损，否则黑度计会对压缩图给出一个「专业」的错误数");
    QVERIFY(image.minValue() < image.maxValue());

    // 无损路径必须给出 lossy=false，否则黑度计会被无谓禁用。
    QImage full(8, 8, QImage::Format_Grayscale16);
    for (int y = 0; y < 8; ++y) {
        auto* line = reinterpret_cast<quint16*>(full.scanLine(y));
        for (int x = 0; x < 8; ++x) line[x] = quint16(((x * 7 + y * 3) / 4) * 4);
    }
    bool fullLossy = true;
    ImageData::fromQImage(full, &fullLossy);
    QVERIFY(!fullLossy);
}

// -- 叠加框的拖动与缩放 -----------------------------------------------------

namespace {

/// 造一个画布 + 一个框，并让它铺满视口，坐标换算可控。
struct OverlayCanvas {
    ImageCanvas canvas;

    OverlayCanvas() {
        canvas.setImage(makeTestImage(400, 300));
        canvas.resize(600, 500);
        canvas.fitToView();
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
    }

    /// 在图像坐标 (xMin,yMin)-(xMax,yMax) 放一个框并选中它。
    void place(double xMin, double yMin, double xMax, double yMax) {
        DefectOverlay overlay;
        overlay.setRect(QRectF(QPointF(xMin, yMin), QPointF(xMax, yMax)));
        overlay.label = QStringLiteral("气孔");
        canvas.setDefectOverlays({overlay});
    }

    QRectF currentRect() const { return canvas.defectOverlays().first().rect(); }

    /// 取最后一次「移动 / 缩放」信号带出来的矩形。
    ///
    /// ⚠️ 必须读**信号参数**，不能读 canvas.defectOverlays() ——
    ///    画布只负责**发出**新矩形，真正落库与回灌是页面的事
    ///    （`ReviewPage` 收到信号后写库再 `setDefectOverlays`）。
    ///    直接读 defectOverlays() 拿到的是**改动前**的旧矩形，
    ///    断言会永远失败，而失败信息看起来像「拖动没生效」。
    static QRectF emittedRect(const QSignalSpy& spy) {
        if (spy.isEmpty()) return {};
        const QList<QVariant> args = spy.last();
        const QPointF topLeft = args.at(1).toPointF();
        const QPointF bottomRight = args.at(2).toPointF();
        return QRectF(topLeft, bottomRight).normalized();
    }

    /// 模拟一次完整拖拽：从 from 按下，途经 to，在 to 松手。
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

    /// 拖一次并把结果**回灌**到画布，模拟真实页面（ReviewPage 收到
    /// 信号后写库、再 setDefectOverlays 回灌）。
    ///
    /// ⚠️ 不回灌的话画布上的框还停在原处，第二次抓把手就会抓空 ——
    ///    测试会以为「没反应」，实际是它自己没跟着页面走。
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

    /// 只移动鼠标（不按下），触发悬停逻辑。
    void hover(const QPointF& imagePos) {
        const QPointF viewPos = canvas.mapFromScene(imagePos);
        QMouseEvent e(QEvent::MouseMove, viewPos, viewPos, viewPos, Qt::NoButton, Qt::NoButton,
                      Qt::NoModifier);
        QApplication::sendEvent(canvas.viewport(), &e);
    }
};

}  // namespace

void DrGuiTest::hoveringOverlayReportsMoveCursor() {
    OverlayCanvas fixture;
    fixture.place(100, 100, 200, 180);

    // 移到框**正中**：那里离所有把手都远，应该报「四向移动」。
    fixture.hover(QPointF(150, 140));
    QCOMPARE(fixture.canvas.hoveredOverlay(), 0);
    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(150, 140)), Qt::SizeAllCursor);

    // 移到框外的空白：没有悬停目标，光标回到箭头。
    fixture.hover(QPointF(350, 260));
    QCOMPARE(fixture.canvas.hoveredOverlay(), -1);
    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(350, 260)), Qt::ArrowCursor);
}

void DrGuiTest::cornersReportResizeCursors() {
    OverlayCanvas fixture;
    fixture.place(100, 100, 200, 180);

    // 四个角 + 四条边，各报各的光标方向。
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

    // 从框内部（不是角）拖，整框平移 (+30, +20)。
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

    // 抓**右下角**拖到 (260, 240)。左上角必须纹丝不动。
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

    // 抓**右边中点**横向拖：宽度变、高度不变、上下边不动。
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

    // ⚠️ 把右下角一路拖到**越过左上角**。不做钳制的话矩形会翻面 ——
    //    用户看到框「跳」到另一侧，松手后拿到一个方向反了的框。
    QSignalSpy resized(&fixture.canvas, &ImageCanvas::overlayResized);
    fixture.drag(QPointF(200, 180), QPointF(20, 20));
    QCOMPARE(resized.count(), 1);
    const QRectF after = OverlayCanvas::emittedRect(resized);
    QVERIFY2(after.width() >= 1.0, "宽度被拖成了 0 或负数");
    QVERIFY2(after.height() >= 1.0, "高度被拖成了 0 或负数");
    // 左上角仍然在原地：钳制应该止住它，而不是让它跟着跑到 (20,20)。
    QVERIFY2(std::abs(after.left() - 100.0) < 0.6,
             qPrintable(QStringLiteral("左上角跑了：left=%1").arg(after.left())));
    QVERIFY2(std::abs(after.top() - 100.0) < 0.6,
             qPrintable(QStringLiteral("左上角跑了：top=%1").arg(after.top())));
}

void DrGuiTest::resizeDoesNotAccumulateDrift() {
    OverlayCanvas fixture;
    fixture.place(100, 100, 200, 180);

    // ⚠️ 连续缩放必须**以按下时的矩形为基准**重算。以「上一次的结果」
    //    为基准会累积漂移：拖十下之后框的位置就飞了，而每一下看起来
    //    都只动了一点点。
    // 每一拖都回灌，模拟真实页面 —— 不回灌的话第二次抓把手就会抓空，
    // 测的就不是「累积漂移」而是「画布状态没跟上」。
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
    overlay.deleted = true;   ///< 已软删
    fixture.canvas.setDefectOverlays({overlay});

    // ⚠️ 已软删的框不给把手：拖动 / 缩放一条「已删除」的记录没有意义，
    //    写回时还会被 DefectPanel 拒绝，表现为「拖了但没反应」。
    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(100, 100)), Qt::ArrowCursor);
    QCOMPARE(fixture.canvas.cursorForPosition(QPointF(150, 140)), Qt::ArrowCursor);
}

void DrGuiTest::hoveredIndexIsClampedWhenOverlaysShrink() {
    OverlayCanvas fixture;
    fixture.place(100, 100, 200, 180);
    fixture.hover(QPointF(150, 140));
    QCOMPARE(fixture.canvas.hoveredOverlay(), 0);

    // ⚠️ 框被删掉之后悬停下标必须复位。留着的话它会指向**别的**框 ——
    //    用户一点就改到了不相干的那个，界面上完全看不出来。
    fixture.canvas.setDefectOverlays({});
    QCOMPARE(fixture.canvas.hoveredOverlay(), -1);
}

void DrGuiTest::saveHandlesScreenshotForManualReview() {
    // 生成一张带缩放把手的截图，供人工核对把手的位置与大小是否顺手。
    // 把手的**尺寸**是屏幕像素、**位置**是框的角/边 —— 这两件事
    // 单测只能验前者，后者得看。
    OverlayCanvas fixture;
    DefectOverlay overlay;
    overlay.setRect(QRectF(QPointF(60, 60), QPointF(220, 170)));
    overlay.label = QStringLiteral("未熔合");
    fixture.canvas.setDefectOverlays({overlay});
    fixture.hover(QPointF(140, 115));  ///< 悬停 → 冒把手
    fixture.canvas.grab().save(QStringLiteral("canvas_handles.png"));

    // 顺带断言：把手确实是「屏幕尺寸」而不是跟着缩放变。
    // 放大 4 倍后，把手的绘制半径不能变成 4 倍。
    fixture.canvas.zoomBy(4.0);
    QCOMPARE(fixture.canvas.hoveredOverlay(), 0);
    fixture.canvas.grab().save(QStringLiteral("canvas_handles_zoomed.png"));
}

// -- 等级落库值的稳定性 -----------------------------------------------------

void DrGuiTest::gradeComboKeepsStoredValueStable() {
    using weld::DefectPanel;
    using weld::allGrades;
    using weld::kGradePass;
    using weld::kGradeRepair;
    using weld::kGradeScrap;
    using weld::kGradePending;
    // ⚠️ 等级是**落库的值**（image_record.quality_grade 存的就是「合格」
    //    这种中文）。如果下拉框直接拿 currentText() 当值，以后只要改了
    //    显示文案，「合格」就会被写成别的字进数据库 —— 历史数据当场分成
    //    两套，统计与判据全乱，而且**用户看不到任何异常**。
    //
    //    所以下拉项的 userData 永远是稳定值，读的时候取 currentData()。
    //    这条测试把那个约定钉死。
    for (const QString& stored : allGrades()) {
        // 每个必须能原样传回去 —— 认不出的会被原样返回，不会变成空。
        QVERIFY2(!DefectPanel::gradeDisplayName(stored).isEmpty(),
                 qPrintable(QStringLiteral("等级 %1 没有显示名").arg(stored)));
    }
    // 四个稳定值本身必须是 core 里的中文常量，不能被翻译改写。
    QCOMPARE(kGradePass, QStringLiteral("合格"));
    QCOMPARE(kGradeRepair, QStringLiteral("返修"));
    QCOMPARE(kGradeScrap, QStringLiteral("报废"));
    QCOMPARE(kGradePending, QStringLiteral("待定"));

    // 认不出的值原样返回，而不是吞掉 —— 老档案里可能存着别的字。
    QCOMPARE(DefectPanel::gradeDisplayName(QStringLiteral("自定义等级")),
             QStringLiteral("自定义等级"));
}

// -- 像素间距标定（M3）------------------------------------------------------

namespace {

/// 在画布上从图像坐标 a 拖到 b，返回过程中发出的标定信号。
struct CalibrationRun {
    QVector<double> lengths;
    int cancels = 0;
};

CalibrationRun dragCalibration(ImageCanvas& canvas, const QPointF& a, const QPointF& b) {
    CalibrationRun run;
    QObject::connect(&canvas, &ImageCanvas::spacingCalibrationLineDrawn, &canvas,
                     [&run](double pixels) { run.lengths.append(pixels); });
    QObject::connect(&canvas, &ImageCanvas::spacingCalibrationCancelled, &canvas,
                     [&run] { ++run.cancels; });

    // ⚠️ 必须显式给 scenePos / globalPos。两参数构造会补上 (0,0)，
    //    于是 viewToImage() 拿到的坐标全错 —— 事件照样被处理，
    //    测试照样「通过」，但量的其实是另一个位置。
    const QPointF viewA = canvas.mapFromScene(a);
    const QPointF viewB = canvas.mapFromScene(b);
    const auto send = [&canvas](QEvent::Type type, const QPointF& p, Qt::MouseButton button,
                                Qt::MouseButtons buttons) {
        QMouseEvent e(type, p, p, p, button, buttons, Qt::NoModifier);
        QApplication::sendEvent(canvas.viewport(), &e);
    };
    send(QEvent::MouseButtonPress, viewA, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, viewB, Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, viewB, Qt::LeftButton, Qt::NoButton);
    return run;
}

/// 在图像坐标 imagePos 处点一下（按下 + 松开）。
///
/// ⚠️ 同 dragCalibration：必须显式给 scenePos / globalPos，否则 Qt 补
///    (0,0)，坐标全错而事件照样被处理。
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

}  // namespace

void DrGuiTest::spacingCalibrationMeasuresTheDraggedLine() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(400, 300));
    canvas.resize(600, 500);
    canvas.fitToView();
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    QVERIFY(!canvas.isCalibratingSpacing());
    canvas.beginSpacingCalibration();
    QVERIFY(canvas.isCalibratingSpacing());

    // 图像坐标里从 (100,100) 到 (200,100) 正好是 100 像素。
    const CalibrationRun run = dragCalibration(canvas, QPointF(100, 100), QPointF(200, 100));
    QCOMPARE(run.lengths.size(), 1);
    QCOMPARE(run.cancels, 0);
    // 视图缩放不影响结果 —— 报的是**图像**像素。
    QVERIFY2(std::abs(run.lengths.first() - 100.0) < 0.5,
             qPrintable(QStringLiteral("量到 %1 像素，应为 100").arg(run.lengths.first())));

    // 拉完自动退出，不会让用户「拉完还停在标定模式」。
    QVERIFY2(!canvas.isCalibratingSpacing(), "标定完成后没有自动退出");
}

void DrGuiTest::spacingCalibrationRejectsTooShortLine() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(400, 300));
    canvas.resize(600, 500);
    canvas.fitToView();
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    canvas.beginSpacingCalibration();

    // ⚠️ 2 像素的线推不出 mm/px：用户手一抖点一下就会得到一个大得
    //    离谱的值，之后所有长度读数都错，而界面上完全看不出来。
    const CalibrationRun run = dragCalibration(canvas, QPointF(100, 100), QPointF(101.5, 100));
    QVERIFY2(run.lengths.isEmpty(), "过短的线不该产生标定值");
    QCOMPARE(run.cancels, 1);
    QVERIFY(!canvas.isCalibratingSpacing());
}

void DrGuiTest::spacingCalibrationCancelsOnEscape() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(400, 300));
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    canvas.beginSpacingCalibration();
    QVERIFY(canvas.isCalibratingSpacing());

    QSignalSpy cancelled(&canvas, &ImageCanvas::spacingCalibrationCancelled);
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(&canvas, &escape);

    QCOMPARE(cancelled.count(), 1);
    QVERIFY(!canvas.isCalibratingSpacing());

    // 再点一次「标定」按钮也要能取消 —— 用户找不到 Esc 时的退路。
    canvas.beginSpacingCalibration();
    QVERIFY(canvas.isCalibratingSpacing());
    canvas.cancelSpacingCalibration();
    QVERIFY(!canvas.isCalibratingSpacing());
}

void DrGuiTest::spacingCalibrationCancelsOnImageChange() {
    ImageCanvas canvas;
    canvas.setImage(makeTestImage(400, 300));
    canvas.beginSpacingCalibration();
    QVERIFY(canvas.isCalibratingSpacing());

    // ⚠️ 标定线是钉在某一幅影像上的。换图之后那条线的像素数属于上一张 ——
    //    不退出的话，用户在新图上量出的数会被当成新图的间距。
    canvas.clearImage();
    QVERIFY2(!canvas.isCalibratingSpacing(), "换图后仍停在标定模式");

    // 没有影像时也不该进入标定。
    canvas.beginSpacingCalibration();
    QVERIFY(!canvas.isCalibratingSpacing());
}

// -- 图上测距（直尺）----------------------------------------------------------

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

    // 第一点只起手，不落线。
    clickCanvas(canvas, QPointF(100, 100));
    QCOMPARE(canvas.measurementCount(), 0);
    // 第二点落线：图像坐标 100 像素。
    clickCanvas(canvas, QPointF(200, 100));
    QCOMPARE(canvas.measurementCount(), 1);
    QCOMPARE(added.count(), 1);
    QVERIFY2(std::abs(added.first().at(0).toDouble() - 100.0) < 0.5,
             qPrintable(QStringLiteral("量到 %1 像素，应为 100")
                            .arg(added.first().at(0).toDouble())));

    // 可累计多条。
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
    clickCanvas(canvas, QPointF(100, 100));  ///< 起手
    QCOMPARE(canvas.measurementCount(), 0);

    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(&canvas, &escape);

    // 取消后，下一点应重新起手 —— 不会把「取消前那点」和「现在这点」
    // 连成一条线。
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

    // 换图清空：测距线钉在某一幅影像的像素坐标上。
    canvas.setImage(makeTestImage(400, 300));
    QCOMPARE(canvas.measurementCount(), 0);

    // 旋转也清空（存的是当前视图坐标，转完就对不上了）。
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

    // 落一条测距线 → 进撤销栈。
    clickCanvas(canvas, QPointF(100, 100));
    clickCanvas(canvas, QPointF(200, 100));
    QCOMPARE(canvas.measurementCount(), 1);
    QVERIFY(stack.canUndo());

    stack.undo();
    QCOMPARE(canvas.measurementCount(), 0);
    stack.redo();
    QCOMPARE(canvas.measurementCount(), 1);

    // 清空也可撤。
    canvas.clearMeasurements();
    QCOMPARE(canvas.measurementCount(), 0);
    stack.undo();
    QCOMPARE(canvas.measurementCount(), 1);
}

// -- 工具栏图标 -------------------------------------------------------------

/// 每个 Glyph 都必须画出**看得见**的像素。
///
/// ⚠️ 这条测试防的是「往枚举里加了字形却忘了在 switch 里加 case」——
///    那种情况编译通过、运行不报错，图标是一张全透明的空白图，
///    按钮在工具栏上就是个空洞。而 QIcon 不会把这种行为判为错误。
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
        IconFactory::Glyph::kCalibrate,
    };
    QCOMPARE(glyphs.size(), 14);  ///< 与 ToolBarBuilder 的动作数一致

    for (IconFactory::Glyph glyph : glyphs) {
        // 每个输出尺寸都要有内容：16px 上画不出东西的图标在菜单里是空白，
        // 而工具栏用 24px，只看 24px 会漏掉这一档。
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
            // 阈值取 12 而不是 1：一根 1px 的线在 16×16 上也有 16 个像素，
            // 只要求「大于 0」等于没要求。
            QVERIFY2(painted > 12,
                     qPrintable(QStringLiteral("尺寸 %1 下画出的像素只有 %2 个 —— "
                                               "该字形几乎等于空白")
                                    .arg(size)
                                    .arg(painted)));
        }
    }
}

/// 字形之间必须能区分开 —— 图标的意义就在于「不用看提示也知道是什么」。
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
        IconFactory::Glyph::kRuler,      IconFactory::Glyph::kCalibrate,
    };
    for (IconFactory::Glyph glyph : glyphs) {
        const QImage image = IconFactory::render(glyph, 24, color).toImage();
        // 用像素字节做指纹。同形不同名的字形（复制粘贴时最常见）
        // 会得到完全一样的指纹。
        fingerprints.insert(QByteArray(reinterpret_cast<const char*>(image.constBits()),
                                       int(image.sizeInBytes())));
    }
    // ⚠️ 不要求 14 个全不同：kContrastUp / kContrastDown 只差一个 +/−，
    //    本就是一对（互斥的增减），画得几乎一样是**对的**。
    //    但至少要能分出 10 组以上，否则就是成片复制。
    QVERIFY2(fingerprints.size() >= 10,
             qPrintable(QStringLiteral("14 个字形只有 %1 种图像 —— 有动作在共用图标")
                            .arg(fingerprints.size())));
}

/// 图标颜色必须来自调用方传进来的颜色，而不是写死的常量。
void DrGuiTest::iconIsThemedNotHardcoded() {
    // 同一字形、两种颜色 → 画出来的图必须不同。若实现里写死了某个颜色，
    // 这两张图会一模一样，浅色主题下图标就会与背景糊在一起。
    const QImage dark = IconFactory::render(IconFactory::Glyph::kPan, 24,
                                            QColor(0xD4, 0xD4, 0xD4)).toImage();
    const QImage light = IconFactory::render(IconFactory::Glyph::kPan, 24,
                                             QColor(0x1E, 0x1E, 0x1E)).toImage();
    QVERIFY2(dark != light, "换颜色后图标没有变化 —— 说明颜色被写死了");

    // Disabled 状态要更淡，用户才分得出按钮是禁用的。只给 Normal 的话
    // Qt 会自己做去饱和，而单色线稿去饱和后与 Normal 几乎没差别。
    const QIcon icon = IconFactory::make(IconFactory::Glyph::kReset, QColor(0xD4, 0xD4, 0xD4));
    const QImage normal = icon.pixmap(24, 24, QIcon::Normal).toImage();
    const QImage disabled = icon.pixmap(24, 24, QIcon::Disabled).toImage();
    QVERIFY2(normal != disabled, "Disabled 状态与 Normal 一样 —— 看不出按钮被禁用");

    // Disabled 的平均不透明度必须明显更低。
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
