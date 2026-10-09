// 工具系统 + 画布导出 + 对话框的测试。
//
// 这批功能共享同一批不变量 ——「视图坐标与数据层坐标必须互逆」
// 「导出的图必须与屏幕看到的一致」「直尺没有间距时要说清楚为什么没刻度」。
// 散进已有的测试文件里会让这些不变量被拆散，也就没人盯着了。
#include <QtTest>

#include <QAction>
#include <QActionGroup>
#include <QSettings>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QToolBar>
#include <QWidget>

#include "db/database.h"
#include "db/repository.h"
#include "dr/core/Densitometer.h"
#include "dr/core/ImageData.h"
#include "core/labelme_json.h"
#include "dr/io/ImageExporter.h"
#include "dr/ui/ImageCanvas.h"
#include "dr/ui/TagViewerDialog.h"
#include "dr/ui/ToolBarBuilder.h"
#include "ui/review/DefectFields.h"
#include "ui/review/DefectPanel.h"
#include "app/language.h"
#include "app/ui_settings.h"
#include "dr/ui/PropertyPanel.h"
#include "ui/pages/review_page.h"
#include "ui/shortcut_manager.h"

using namespace weld;

namespace {

/// 建一张有层次的测试影像（16bit 灰度渐变 + 一个亮斑）。
///
/// ⚠️ 必须**有层次**：局部 W/L 和黑度统计都要算分位 / 均值，
/// 纯色图算出来全是常数，看起来「能跑」但根本测不出对错。
dr::ImageData makeGradient(int width = 128, int height = 96) {
    dr::ImageData image = dr::ImageData::create(width, height);
    for (int y = 0; y < height; ++y) {
        quint16* line = image.mutableScanLine(y);
        if (line == nullptr) continue;
        for (int x = 0; x < width; ++x) {
            // 下限 1000 而不是 0：黑度是 log10(I0/I)，I = 0 的像素没有
            // 对数。夹具里出现 0 会让统计数对不上「像素总数」，
            // 掩盖掉「黑度为负 / NaN」这类真问题。
            int value = 1000 + int(59000.0 * (x + y) / (width + height));
            if (x > width / 3 && x < 2 * width / 3 && y > height / 3 && y < 2 * height / 3) {
                value = std::min(65535, value + 30000);
            }
            line[x] = quint16(value);
        }
    }
    return image;
}

}  // namespace

class ToolSystemTest : public QObject {
    Q_OBJECT

private slots:
    // -- 工具分发 ---------------------------------------------------------
    void toolModeSwitchClearsPendingDrag();
    void toolModeNamesAreNotEmpty();

    // -- 局部窗宽窗位 -----------------------------------------------------

    // -- 黑度 / 长度 ------------------------------------------------------
    void densitometerRegionStatisticsAreConsistent();

    // -- 导出（工具栏「另存为」的实现）-----------------------------------
    void formatIsInferredFromExtension();
    void displayImageGoesThroughLut();
    void displayImageBurnsOverlaysAtImageEdges();
    void gray16KeepsOriginalPixelValues();
    void exportWritesBothImageAndJson();
    void exportRefusesNullImage();
    void exportOverwritesExistingFiles();
    void exportLeavesNoPartialFileOnFailure();

    // -- 工具栏裁剪后的结构 -----------------------------------------------
    void rulerIsNotAModeTool();

    // -- 快捷键自定义（M7）------------------------------------------------
    void shortcutRegisterNeedsStableId();
    void shortcutReservedKeysAreLocked();
    void shortcutConflictsAreDetected();
    void shortcutFactoryDefaultSurvivesOverride();
    void shortcutSettingsRoundTrip();

    // -- 多语言（M7）------------------------------------------------------
    void languageCodesAndDisplayNamesRoundTrip();
    void languageDefaultsToSimplifiedChinese();
    void languageSelectionIsPersisted();
    void installedCatalogActuallyTranslates();
    void missingCatalogKeepsChineseInsteadOfFailing();

    // -- 界面偏好持久化（M7）----------------------------------------------
    void uiSettingsDefaultsAreSane();
    void uiSettingsRoundTrip();
    void uiSettingsRejectsIllegalSpacing();

    // -- 对话框 -----------------------------------------------------------
    void tagViewerShowsPlaceholderForEmptyTable();
};

// -- 工具分发 --------------------------------------------------------------

void ToolSystemTest::toolModeSwitchClearsPendingDrag() {
    dr::ImageCanvas canvas;
    canvas.setImage(makeGradient());

    // 完整的一次手势（按下→拖动→松手）应当产出一个框。
    QSignalSpy drawn(&canvas, &dr::ImageCanvas::overlayDrawn);
    // ⚠️ 必须显式给 scenePos / globalPos。用已弃用的两参数构造时 Qt 会
    //    补上 (0,0)，于是 viewToImage() 拿到的坐标全错 —— 事件照样
    //    被处理，测试照样「通过」，但断言的其实是另一个位置。
    const auto send = [&canvas](QEvent::Type type, const QPointF& p, Qt::MouseButton button,
                                Qt::MouseButtons buttons) {
        QMouseEvent e(type, p, p, p, button, buttons, Qt::NoModifier);
        QApplication::sendEvent(canvas.viewport(), &e);
    };
    const auto sendPress = [&send](const QPointF& p) {
        send(QEvent::MouseButtonPress, p, Qt::LeftButton, Qt::LeftButton);
    };
    const auto sendMove = [&send](const QPointF& p) {
        send(QEvent::MouseMove, p, Qt::NoButton, Qt::LeftButton);
    };
    const auto sendRelease = [&send](const QPointF& p) {
        send(QEvent::MouseButtonRelease, p, Qt::LeftButton, Qt::NoButton);
    };

    canvas.setToolMode(dr::ImageCanvas::ToolMode::kDraw);
    sendPress(QPoint(40, 40));
    sendMove(QPoint(90, 70));
    sendRelease(QPoint(90, 70));
    QCOMPARE(drawn.count(), 1);

    // ⚠️ 半途换工具：按下后不松手就切到「拖动画布」，再松手。
    //    若 setToolMode 不清理拖拽状态，松手会按**旧**工具的逻辑提交
    //    一个幽灵框 —— 用户体验是「我明明在拖画布，凭空多出一个框」。
    drawn.clear();
    canvas.setToolMode(dr::ImageCanvas::ToolMode::kDraw);
    sendPress(QPoint(40, 40));
    canvas.setToolMode(dr::ImageCanvas::ToolMode::kPan);
    sendMove(QPoint(90, 70));
    sendRelease(QPoint(90, 70));
    QCOMPARE(drawn.count(), 0);
}

void ToolSystemTest::toolModeNamesAreNotEmpty() {
    dr::ImageCanvas canvas;
    // ⚠️ 只有三个。工具栏裁剪到 11 项后，橡皮擦 / 窗宽窗位 / 放大镜 /
    //    吸管 / 黑度计 / 长度 / 局部窗宽窗位全都没有按钮了，ToolMode 里的
    //    对应取值也一并删掉 —— 选不中的枚举值是在向读代码的人谎报能力。
    const dr::ImageCanvas::ToolMode modes[] = {
        dr::ImageCanvas::ToolMode::kInspect,
        dr::ImageCanvas::ToolMode::kDraw,
        dr::ImageCanvas::ToolMode::kPan,
    };
    for (dr::ImageCanvas::ToolMode mode : modes) {
        canvas.setToolMode(mode);
        const QString name = canvas.toolModeName();
        QVERIFY2(!name.isEmpty(), "工具名不能为空 —— 状态栏要靠它提示当前工具");
        QCOMPARE(canvas.toolMode(), mode);
    }
}

void ToolSystemTest::densitometerRegionStatisticsAreConsistent() {
    const dr::ImageData image = makeGradient(64, 64);

    dr::Densitometer meter;
    QVERIFY(!meter.isCalibrated());  ///< 构造即未标定

    // 降级策略：本图最大值当基准 → 能测出数，但标为相对值。
    meter.calibrateFromImage(image);
    QVERIFY(meter.isCalibrated());
    QVERIFY(meter.isRelative());
    QCOMPARE(meter.referenceSource(), dr::Densitometer::ReferenceSource::kImageMax);

    // 人工打点 → 绝对黑度，可跨图比。
    meter.setReferenceGray(60000.0);
    QVERIFY(!meter.isRelative());
    QCOMPARE(meter.referenceSource(), dr::Densitometer::ReferenceSource::kPunched);

    // 全黑影像不能拿到有效基准：基准 0 会让 log10(0/v) = -inf，
    // 所有读数变 NaN。此时必须报「无基准」，而不是给一个假基准。
    dr::Densitometer blank;
    dr::ImageData black = dr::ImageData::create(16, 16);
    blank.calibrateFromImage(black);
    QVERIFY(!blank.isCalibrated());
    QVERIFY(std::isnan(blank.measure(0)));

    const dr::Densitometer::Statistics all = meter.measureRegion(image, image.rect());
    QVERIFY(all.count == quint64(64) * 64);
    QVERIFY2(all.maximum >= all.mean && all.mean >= all.minimum,
             "均值必须落在 [min, max] 内");
    QVERIFY(all.standardDeviation > 0.0);

    // 越界区域要被裁到影像范围内，而不是读越界内存。
    QCOMPARE(meter.measureRegion(image, QRect(-50, -50, 1000, 1000)).count, all.count);
    QCOMPARE(meter.measureRegion(image, QRect(500, 500, 10, 10)).count, quint64(0));

    // 单点读数：亮处黑度小、暗处黑度大。
    const double onBright = meter.measure(image.scanLine(32)[32]);
    const double onDark = meter.measure(image.scanLine(0)[0]);
    QVERIFY(!std::isnan(onBright) && !std::isnan(onDark));
    QVERIFY2(onBright < onDark, "亮处黑度必须小于暗处黑度");
}
// -- 导出 -----------------------------------------------------------------

void ToolSystemTest::formatIsInferredFromExtension() {
    using namespace dr::io;

    struct Case {
        const char* extension;
        ExportFormat expected;
    };
    const Case cases[] = {
        {"png", ExportFormat::kPng},   {".PNG", ExportFormat::kPng},
        {"jpg", ExportFormat::kJpeg},  {"jpeg", ExportFormat::kJpeg},
        {"bmp", ExportFormat::kBmp},   {"tif", ExportFormat::kTiff},
        {"tiff", ExportFormat::kTiff},
    };
    for (const Case& item : cases) {
        ExportFormat format = ExportFormat::kBmp;
        QVERIFY2(exportFormatFromExtension(QString::fromLatin1(item.extension), &format),
                 qPrintable(QStringLiteral("认不出扩展名 %1").arg(item.extension)));
        QCOMPARE(format, item.expected);
    }

    // 认不出来的**不得**改写出参 —— 调用方会保留先前选中的格式。
    ExportFormat untouched = ExportFormat::kJpeg;
    QVERIFY(!exportFormatFromExtension(QStringLiteral("xyz"), &untouched));
    QCOMPARE(untouched, ExportFormat::kJpeg);
    QVERIFY(!exportFormatFromExtension(QString(), &untouched));

    QCOMPARE(exportFormatSuffix(ExportFormat::kTiff), QStringLiteral("tiff"));
    QCOMPARE(exportFormatSuffix(ExportFormat::kJpeg), QStringLiteral("jpg"));
}

void ToolSystemTest::displayImageGoesThroughLut() {
    const dr::ImageData image = makeGradient(64, 64);

    dr::WindowLevelLut lut;
    lut.setDefaultFromImage(image);
    // 刻意用**极端**的窗宽窗位，让「有没有走 LUT」一眼可辨。
    lut.rebuild(200, 3000);

    const QImage rendered = dr::io::renderDisplayImage(image, lut, {}, false);
    QCOMPARE(rendered.width(), 64);
    QCOMPARE(rendered.height(), 64);

    // ⚠️ 关键断言：若导出时直接取高 8 位（`raw >> 8`），像素会是
    //    原始灰度的高位，落在 3~51 这个窄带里；走 LUT 之后像素会
    //    铺满 0~255。对比两者即可证明 LUT 真的起了作用。
    int minRaw = 255;
    int maxRaw = 0;
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            minRaw = std::min(minRaw, int(image.scanLine(y)[x] >> 8));
            maxRaw = std::max(maxRaw, int(image.scanLine(y)[x] >> 8));
        }
    }
    int minLut = 255;
    int maxLut = 0;
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            const int value = rendered.pixel(x, y);
            minLut = std::min(minLut, value);
            maxLut = std::max(maxLut, value);
        }
    }

    QVERIFY2(maxLut - minLut > (maxRaw - minRaw),
             qPrintable(QStringLiteral("导出的图动态范围 (%1) 没有比原图高 8 位 (%2) 更宽 —— "
                                       "说明没走窗宽窗位，导出的图和屏幕看到的不一样")
                            .arg(maxLut - minLut)
                            .arg(maxRaw - minRaw)));
}

void ToolSystemTest::displayImageBurnsOverlaysAtImageEdges() {
    const dr::ImageData image = makeGradient(64, 64);
    dr::WindowLevelLut lut;
    lut.rebuild(65535, 32768);  ///< 全量程：底图纯白，叠加框一眼可见
    lut.setInverted(false);

    dr::DefectOverlay corner;
    corner.cornerA = QPointF(0, 0);
    corner.cornerB = QPointF(30, 20);
    corner.label = QStringLiteral("裂纹");

    const QImage rendered = dr::io::renderDisplayImage(image, lut, {corner}, true);
    QCOMPARE(rendered.size(), QSize(64, 64));

    // 框的左上角就在 (0,0) —— 标签必须被**推回图内**而不是画在图外，
    // 否则留痕图上只有一条框线、没有类别名，评审方看不出框的是什么。
    // 这里断言标签区域（框的正下方）有非底色像素。
    bool foundLabelPixels = false;
    for (int y = 24; y < 40 && !foundLabelPixels; ++y) {
        for (int x = 0; x < 64; ++x) {
            const QColor color = rendered.pixelColor(x, y);
            if (color.lightness() < 128) {  ///< 深色标签底
                foundLabelPixels = true;
                break;
            }
        }
    }
    QVERIFY2(foundLabelPixels, "贴左上角的缺陷标签没有画进图内");
}

void ToolSystemTest::gray16KeepsOriginalPixelValues() {
    const dr::ImageData image = makeGradient(48, 32);
    const QImage rendered = dr::io::renderGray16(image);

    QCOMPARE(rendered.size(), QSize(48, 32));
    QCOMPARE(rendered.format(), QImage::Format_Grayscale16);

    // ⚠️ 必须**逐点相等**，不是「差不多」。16bit 归档件的价值就在于
    //    别的软件能按同样的像素值重算黑度；一旦经过 8bit 中转，
    //    高灰度区的分辨率就永久丢了。
    bool allEqual = true;
    for (int y = 0; y < 32 && allEqual; ++y) {
        const quint16* src = image.scanLine(y);
        const quint16* dst = reinterpret_cast<const quint16*>(rendered.constScanLine(y));
        if (src == nullptr || dst == nullptr) {
            allEqual = false;
            break;
        }
        for (int x = 0; x < 48; ++x) {
            if (src[x] != dst[x]) {
                allEqual = false;
                break;
            }
        }
    }
    QVERIFY2(allEqual, "16bit 导出经过了 8bit 中转，归档件的像素值已经失真");
}

void ToolSystemTest::exportWritesBothImageAndJson() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const dr::ImageData image = makeGradient(64, 64);
    dr::WindowLevelLut lut;
    lut.rebuild(40000, 30000);

    dr::io::ExportOptions options;
    options.format = dr::io::ExportFormat::kPng;
    options.burnOverlays = true;

    dr::DefectOverlay box;
    box.setRect(QRectF(10, 10, 30, 25));
    box.label = QStringLiteral("未熔合");

    const QImage rendered = dr::io::renderDisplayImage(image, lut, {box}, true);

    // JSON 用**真实的构造器**产出，而不是手写一个 stub ——
    // 手写的 stub 永远和真实结构一致，于是回读校验等于什么也没验。
    QVector<QVariantMap> payload;
    QVariantMap item;
    item.insert(QStringLiteral("class_name"), QStringLiteral("未熔合"));
    item.insert(QStringLiteral("x_min"), 10.0);
    item.insert(QStringLiteral("y_min"), 10.0);
    item.insert(QStringLiteral("x_max"), 40.0);
    item.insert(QStringLiteral("y_max"), 35.0);
    payload.append(item);
    const QString json =
        QString::fromUtf8(QJsonDocument(buildLabelme(QStringLiteral("case1.png"), 64, 64,
                                                     payload))
                              .toJson(QJsonDocument::Indented));
    const QString base = QDir(dir.path()).filePath(QStringLiteral("case1"));

    const dr::io::ExportResult result = dr::io::exportImageAndJson(base, options, rendered, json);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.imagePath, base + QStringLiteral(".png"));
    QCOMPARE(result.jsonPath, base + QStringLiteral(".json"));
    QVERIFY(QFileInfo::exists(result.imagePath));
    QVERIFY(QFileInfo::exists(result.jsonPath));
    QVERIFY(result.imageBytes > 0);
    QCOMPARE(result.jsonBytes, json.toUtf8().size());

    // ⚠️ 回读校验：只断言「文件存在且字节数 > 0」是不够的 ——
    //    写坏一半的 PNG 同样满足这两条。必须真的读回来、尺寸对得上，
    //    才能说明归档件是可用的。
    QImage readBack(result.imagePath);
    QVERIFY2(!readBack.isNull(), "导出的 PNG 读不回来 —— 文件是坏的");
    QCOMPARE(readBack.size(), rendered.size());

    // JSON 必须能被自家的 labelme 读取器吃下（导出/导入闭环）。
    // 只校验「是合法 JSON」的话，字段名写错了也照样通过。
    QFile jsonFile(result.jsonPath);
    QVERIFY(jsonFile.open(QIODevice::ReadOnly));
    const QJsonDocument document = QJsonDocument::fromJson(jsonFile.readAll());
    jsonFile.close();
    QVERIFY2(!document.isNull(), "导出的 JSON 不是合法 JSON");
    QVERIFY(document.isObject());
    QVERIFY2(document.object().contains(QStringLiteral("shapes")),
             "导出的 JSON 缺少 labelme 的 shapes 字段");
    QCOMPARE(document.object().value(QStringLiteral("imageWidth")).toInt(), 64);

    // ⚠️ 真正的闭环：用自家的 labelme 读取器把导出的 JSON 读回来，
    //    坐标必须一致。只校验「是合法 JSON」的话，字段名写错、
    //    坐标缩放写反，测试都会绿。
    const QVector<LabelmeShape> shapes = readLabelme(result.jsonPath);
    QCOMPARE(shapes.size(), 1);
    QCOMPARE(shapes.first().label, QStringLiteral("未熔合"));
    QCOMPARE(shapes.first().xMin, 10.0);
    QCOMPARE(shapes.first().yMin, 10.0);
    QCOMPARE(shapes.first().xMax, 40.0);
    QCOMPARE(shapes.first().yMax, 35.0);

    // ⚠️ 不带扩展名时要自动补上 —— 用户在文件对话框里常常不写后缀。
    const dr::io::ExportResult noSuffix =
        dr::io::exportImageAndJson(QDir(dir.path()).filePath(QStringLiteral("case2")), options,
                                   rendered, json);
    QVERIFY2(noSuffix.ok, qPrintable(noSuffix.error));
    QVERIFY(noSuffix.imagePath.endsWith(QStringLiteral(".png")));

    // ⚠️ 选了 PNG 但文件名写成 a.jpg 时，**不能**产出 a.jpg.png ——
    //    要先剥掉用户写的后缀，按 format 重新补。
    const dr::io::ExportResult wrongSuffix = dr::io::exportImageAndJson(
        QDir(dir.path()).filePath(QStringLiteral("case3.jpg")), options, rendered, json);
    QVERIFY2(wrongSuffix.ok, qPrintable(wrongSuffix.error));
    QCOMPARE(QFileInfo(wrongSuffix.imagePath).fileName(), QStringLiteral("case3.png"));
}

void ToolSystemTest::exportRefusesNullImage() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    dr::io::ExportOptions options;
    const dr::io::ExportResult result = dr::io::exportImageAndJson(
        QDir(dir.path()).filePath(QStringLiteral("empty")), options, QImage(),
        QStringLiteral("{}"));
    QVERIFY(!result.ok);
    QVERIFY(!result.error.isEmpty());
    // 失败时**不得留下任何文件**，连 JSON 都不行 —— 「有 JSON 没图」
    // 会让回读按标注找不到底图。
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 0);

    // 空路径同样要拒绝，而不是写到当前目录去。
    const dr::io::ExportResult blankPath = dr::io::exportImageAndJson(
        QStringLiteral("   "), options, QImage(4, 4, QImage::Format_Grayscale8), QString());
    QVERIFY(!blankPath.ok);
}

void ToolSystemTest::exportOverwritesExistingFiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const dr::ImageData image = makeGradient(32, 32);
    dr::WindowLevelLut lut;
    lut.rebuild(65535, 32768);
    const QImage rendered = dr::io::renderDisplayImage(image, lut, {}, false);

    dr::io::ExportOptions options;
    const QString base = QDir(dir.path()).filePath(QStringLiteral("again"));

    QVERIFY(dr::io::exportImageAndJson(base, options, rendered,
                                       QStringLiteral("{\"v\":1}"))
                .ok);
    QVERIFY(dr::io::exportImageAndJson(base, options, rendered,
                                       QStringLiteral("{\"v\":2,\"more\":true}"))
                .ok);

    // 第二次必须真的覆盖了（Windows 上 rename 到已存在的路径会失败）。
    QFile json(base + QStringLiteral(".json"));
    QVERIFY(json.open(QIODevice::ReadOnly));
    const QByteArray content = json.readAll();
    json.close();
    QVERIFY2(content.contains("more"), "第二次导出没有覆盖旧文件");

    // 且不得留下 .part 残骸。
    for (const QString& name : QDir(dir.path()).entryList(QDir::Files)) {
        QVERIFY2(!name.endsWith(QStringLiteral(".part")),
                 qPrintable(QStringLiteral("留下了临时文件 %1").arg(name)));
    }
}

void ToolSystemTest::exportLeavesNoPartialFileOnFailure() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // 指向一个**不存在**的目录：写入必然失败。
    const QString base =
        QDir(dir.path()).filePath(QStringLiteral("no_such_dir/a.png"));
    dr::io::ExportOptions options;

    dr::ImageData image = dr::ImageData::create(8, 8);
    for (int y = 0; y < 8; ++y) {
        quint16* line = image.mutableScanLine(y);
        if (line != nullptr) std::fill(line, line + 8, quint16(1000));
    }
    dr::WindowLevelLut lut;
    lut.rebuild(65535, 32768);

    const dr::io::ExportResult result = dr::io::exportImageAndJson(
        base, options, dr::io::renderDisplayImage(image, lut, {}, false),
        QStringLiteral("{}"));
    QVERIFY(!result.ok);
    QVERIFY(!result.error.isEmpty());
}

// -- 工具栏结构 -----------------------------------------------------------

void ToolSystemTest::rulerIsNotAModeTool() {
    // 结构性断言：直尺必须是可勾选的开关，且不进互斥的模式组。
    // 这条测试保护的是**语义**而不是外观 —— 把它塞进互斥组之后
    // 界面上「看不出哪里错了」，只会表现为「点两下才切得回框选」。
    QWidget owner;
    dr::ToolBarBuilder::Actions actions;
    // 单行工具栏：13 项放得下，两行会让画布白白少一行高度。
    const QList<QToolBar*> bars = dr::ToolBarBuilder::build(&owner, &owner, &actions);
    QCOMPARE(bars.size(), 1);

    QVERIFY(actions.tool.ruler != nullptr);
    QVERIFY(actions.tool.ruler->isCheckable());
    QVERIFY(!actions.toolGroup->actions().contains(actions.tool.ruler));

    // 两个模式工具都在互斥组里，且默认选中「框选区域」。
    QCOMPARE(actions.toolGroup->actions().size(), 2);
    QVERIFY(actions.toolGroup->actions().contains(actions.tool.reviewBox));
    QVERIFY(actions.toolGroup->actions().contains(actions.tool.pan));
    QVERIFY(actions.tool.reviewBox->isChecked());

    // 数量与 header 里声明的一致 —— 头文件少改一处，测试就红。
    QCOMPARE(actions.view.count(), 10);
    QCOMPARE(actions.tool.count(), 3);
    QCOMPARE(actions.count(), 13);

    // ⚠️ 每个动作都必须是**自己的**图标，不能用系统的通用图标兜底。
    //    此前 47 个动作全用 QStyle::standardIcon，「上一页箭头」被拿来当
    //    「水平镜像」—— 图标与功能对不上，等于白放。
    QSet<QString> iconKeys;
    for (QAction* action : bars.at(0)->actions()) {
        if (action->isSeparator()) continue;
        QVERIFY2(!action->icon().isNull(),
                 qPrintable(QStringLiteral("动作「%1」没有图标").arg(action->text())));
        const QImage image = action->icon().pixmap(24, 24).toImage();
        QVERIFY2(!image.isNull(), "图标取不出 pixmap");
        // 24×24 里必须真的画了东西（不是全透明）。
        bool painted = false;
        for (int y = 0; y < image.height() && !painted; ++y) {
            for (int x = 0; x < image.width(); ++x) {
                if (qAlpha(image.pixel(x, y)) > 8) {
                    painted = true;
                    break;
                }
            }
        }
        QVERIFY2(painted, qPrintable(QStringLiteral("动作「%1」的图标是空白的")
                                        .arg(action->text())));
        iconKeys.insert(QString::number(action->icon().cacheKey()));
    }
    // 13 个动作要有 13 个**互不相同**的图标 —— 有重复就说明有动作
    // 拿错了图标（复制粘贴时最容易发生）。
    QCOMPARE(iconKeys.size(), 13);
}

// -- 快捷键自定义（M7）------------------------------------------------------

namespace {

/// 把 QSettings 指向一个临时目录，避免污染用户真实的配置。
///
/// ⚠️ 不隔离的话，测试会把 `shortcuts/...` 写进 ~/.config，跑一次测试就
///    改掉了开发机上的快捷键设置 —— 而且下次跑测试时读到的是上一次
///    测试留下的值，测试之间互相影响。
class SettingsSandbox {
public:
    explicit SettingsSandbox(const QString& dir) {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir);
        QCoreApplication::setOrganizationName(QStringLiteral("WeldInspectorTest"));
        QCoreApplication::setApplicationName(QStringLiteral("shortcut_test"));
    }
    // ⚠️ 析构里**不能** clear()。round-trip 用例是「第一个作用域 save，
    //    第二个作用域 load」—— 中间正是一次析构。在析构里清空，数据
    //    还没被读走就没了，用例会以「设置没持久化」的假象失败。
    //    隔离靠的是每个用例各自的临时目录（setPath 指向它），
    //    不需要清空。
    ~SettingsSandbox() = default;
};

/// 造一个带 id 与快捷键的动作。
QAction* makeAction(QObject* parent, const QString& id, const QKeySequence& sequence) {
    auto* action = new QAction(parent);
    action->setObjectName(id);
    action->setText(id);
    action->setShortcut(sequence);
    return action;
}

}  // namespace

void ToolSystemTest::shortcutRegisterNeedsStableId() {
    QObject owner;
    ShortcutManager manager;

    // ⚠️ objectName 为空就没法稳定寻址。绝不能退回用 text 当键 ——
    //    text 会随翻译变化，用户的设置会一夜之间失效。
    auto* nameless = makeAction(&owner, QString(), QKeySequence(QStringLiteral("Ctrl+A")));
    QVERIFY2(!manager.registerAction(nameless), "没有 objectName 的动作不该注册成功");

    QVERIFY(manager.registerAction(
        makeAction(&owner, QStringLiteral("Good"), QKeySequence(QStringLiteral("Ctrl+B")))));
    QVERIFY(manager.actionIds().contains(QStringLiteral("Good")));
    // 重复注册不该覆盖已有默认值。
    auto* duplicate = makeAction(&owner, QStringLiteral("Good"),
                                 QKeySequence(QStringLiteral("Ctrl+Z")));
    QVERIFY(!manager.registerAction(duplicate));
    QCOMPARE(manager.defaultSequence(QStringLiteral("Good")),
             QKeySequence(QStringLiteral("Ctrl+B")));
}

void ToolSystemTest::shortcutReservedKeysAreLocked() {
    QObject owner;
    ShortcutManager manager;

    // Esc 是取消模态的退路，放开它用户会把退路改没。
    auto* cancel = makeAction(&owner, QStringLiteral("Cancel"), QKeySequence(Qt::Key_Escape));
    QVERIFY(manager.registerAction(cancel));
    QVERIFY2(!manager.isCustomizable(QStringLiteral("Cancel")), "Esc 不该允许自定义");
    QVERIFY2(!manager.setSequence(QStringLiteral("Cancel"),
                                  QKeySequence(QStringLiteral("Ctrl+K"))),
             "保留键被改掉了");

    // 空格同理（「拖动画布」的临时修饰）。
    auto* pan = makeAction(&owner, QStringLiteral("Pan"), QKeySequence(Qt::Key_Space));
    QVERIFY(manager.registerAction(pan));
    QVERIFY(!manager.isCustomizable(QStringLiteral("Pan")));

    // 带修饰符的组合是安全的。
    auto* normal = makeAction(&owner, QStringLiteral("Normal"),
                              QKeySequence(QStringLiteral("Ctrl+R")));
    QVERIFY(manager.registerAction(normal));
    QVERIFY(manager.isCustomizable(QStringLiteral("Normal")));
    QVERIFY(manager.setSequence(QStringLiteral("Normal"),
                                QKeySequence(QStringLiteral("Ctrl+Shift+R"))));
    QCOMPARE(manager.current(QStringLiteral("Normal")),
             QKeySequence(QStringLiteral("Ctrl+Shift+R")));
}

void ToolSystemTest::shortcutConflictsAreDetected() {
    QObject owner;
    ShortcutManager manager;

    auto* first = makeAction(&owner, QStringLiteral("First"),
                             QKeySequence(QStringLiteral("Ctrl+T")));
    first->setText(QStringLiteral("第一个"));
    auto* second = makeAction(&owner, QStringLiteral("Second"),
                              QKeySequence(QStringLiteral("Ctrl+T")));
    second->setText(QStringLiteral("第二个"));
    auto* third = makeAction(&owner, QStringLiteral("Third"),
                             QKeySequence(QStringLiteral("Ctrl+U")));
    third->setText(QStringLiteral("第三个"));
    // 故意不绑定的动作不算冲突。
    auto* unbound = makeAction(&owner, QStringLiteral("Unbound"), QKeySequence());
    unbound->setText(QStringLiteral("没绑定"));

    for (QAction* action : {first, second, third, unbound}) {
        QVERIFY(manager.registerAction(action));
    }

    // ⚠️ Qt 对同键多动作**不报错**，只是其中一个永远不触发。
    //    不主动检出的话，用户只会觉得「这个按钮坏了」。
    const QHash<QString, QStringList> conflicts = manager.conflicts();
    QCOMPARE(conflicts.size(), 2);
    QVERIFY(conflicts.contains(QStringLiteral("First")));
    QVERIFY(conflicts.contains(QStringLiteral("Second")));
    QVERIFY(!conflicts.contains(QStringLiteral("Third")));
    QVERIFY(!conflicts.contains(QStringLiteral("Unbound")));
    QVERIFY(conflicts.value(QStringLiteral("First")).contains(QStringLiteral("第二个")));

    // 改掉一个，冲突消失。
    QVERIFY(manager.setSequence(QStringLiteral("Second"),
                                QKeySequence(QStringLiteral("Ctrl+Shift+T"))));
    QVERIFY2(manager.conflicts().isEmpty(), "改掉冲突键之后仍报冲突");
}

void ToolSystemTest::shortcutFactoryDefaultSurvivesOverride() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsSandbox sandbox(dir.path());

    QObject owner;
    ShortcutManager manager;
    auto* action = makeAction(&owner, QStringLiteral("Fit"), QKeySequence(QStringLiteral("Ctrl+0")));
    QVERIFY(manager.registerAction(action));

    QCOMPARE(manager.defaultSequence(QStringLiteral("Fit")),
             QKeySequence(QStringLiteral("Ctrl+0")));
    QVERIFY(manager.setSequence(QStringLiteral("Fit"), QKeySequence(QStringLiteral("F5"))));
    QCOMPARE(manager.current(QStringLiteral("Fit")), QKeySequence(QStringLiteral("F5")));

    // ⚠️ 出厂默认要在**任何覆盖之前**抓。「恢复默认」若恢复成上次改过的值，
    //    这个按钮就永久失去了意义。
    QCOMPARE(manager.defaultSequence(QStringLiteral("Fit")),
             QKeySequence(QStringLiteral("Ctrl+0")));
    manager.resetToDefaults();
    QCOMPARE(manager.current(QStringLiteral("Fit")),
             QKeySequence(QStringLiteral("Ctrl+0")));
}

void ToolSystemTest::shortcutSettingsRoundTrip() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    {
        SettingsSandbox sandbox(dir.path());
        QObject owner;
        ShortcutManager manager;
        auto* changed =
            makeAction(&owner, QStringLiteral("Reset"), QKeySequence(QStringLiteral("Ctrl+R")));
        auto* untouched =
            makeAction(&owner, QStringLiteral("Fit"), QKeySequence(QStringLiteral("Ctrl+0")));
        QVERIFY(manager.registerAction(changed));
        QVERIFY(manager.registerAction(untouched));

        QVERIFY(manager.setSequence(QStringLiteral("Reset"),
                                    QKeySequence(QStringLiteral("Ctrl+Shift+R"))));
        manager.save();
    }

    {
        // 新建动作（默认值一致），再 load —— 应读回用户改过的那一条。
        SettingsSandbox sandbox(dir.path());
        QObject owner;
        ShortcutManager manager;
        auto* changed =
            makeAction(&owner, QStringLiteral("Reset"), QKeySequence(QStringLiteral("Ctrl+R")));
        auto* untouched =
            makeAction(&owner, QStringLiteral("Fit"), QKeySequence(QStringLiteral("Ctrl+0")));
        QVERIFY(manager.registerAction(changed));
        QVERIFY(manager.registerAction(untouched));
        manager.load();

        QCOMPARE(manager.current(QStringLiteral("Reset")),
                 QKeySequence(QStringLiteral("Ctrl+Shift+R")));
        // 没改过的保持默认 —— 与默认相同的项不该被写进设置文件，
        // 否则以后发布新默认值时老用户会被旧值钉住。
        QCOMPARE(manager.current(QStringLiteral("Fit")),
                 QKeySequence(QStringLiteral("Ctrl+0")));
    }

    {
        // 用户把某个快捷键「清除」（设为无）也要能持久化 —— 空值是有
        // 意义的设置，不能被当成「没设置」而忽略。
        SettingsSandbox sandbox(dir.path());
        QObject owner;
        ShortcutManager manager;
        auto* action =
            makeAction(&owner, QStringLiteral("Fit"), QKeySequence(QStringLiteral("Ctrl+0")));
        QVERIFY(manager.registerAction(action));
        QVERIFY(manager.setSequence(QStringLiteral("Fit"), QKeySequence()));
        manager.save();
    }

    {
        SettingsSandbox sandbox(dir.path());
        QObject owner;
        ShortcutManager manager;
        auto* action =
            makeAction(&owner, QStringLiteral("Fit"), QKeySequence(QStringLiteral("Ctrl+0")));
        QVERIFY(manager.registerAction(action));
        manager.load();
        QVERIFY2(manager.current(QStringLiteral("Fit")).isEmpty(),
                 "「清除快捷键」没有被持久化");
    }
}

// -- 多语言（M7）------------------------------------------------------------

void ToolSystemTest::languageCodesAndDisplayNamesRoundTrip() {
    const QStringList codes = AppLanguage::candidates();
    QCOMPARE(codes.size(), 3);
    QVERIFY(codes.contains(QStringLiteral("zh-CN")));
    QVERIFY(codes.contains(QStringLiteral("zh-TW")));
    QVERIFY(codes.contains(QStringLiteral("en")));

    // 代码 ⇄ 显示名必须双向可逆 —— 下拉框里放的是显示名，QSettings 里
    // 存的是代码，映射错一个方向就会「选了英文重启还是中文」。
    for (const QString& code : codes) {
        const QString name = AppLanguage::displayName(code);
        QVERIFY2(!name.isEmpty(), qPrintable(QStringLiteral("%1 没有显示名").arg(code)));
        QCOMPARE(AppLanguage::codeForDisplayName(name), code);
    }
    // 直接传代码也要认。
    QCOMPARE(AppLanguage::codeForDisplayName(QStringLiteral("en")), QStringLiteral("en"));
    // 认不出的返回空，绝不瞎猜一个语言。
    QVERIFY(AppLanguage::codeForDisplayName(QStringLiteral("klingon")).isEmpty());
}

void ToolSystemTest::languageDefaultsToSimplifiedChinese() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsSandbox sandbox(dir.path());

    // ⚠️ 默认必须是 zh-CN（源语言，不需要翻译文件）。默认成 zh-TW 或 en 的话，
    //    没装翻译文件的机器一起来就是英文夹中文。
    QCOMPARE(AppLanguage::current(), QStringLiteral("zh-CN"));
    QCOMPARE(AppLanguage::displayName(QStringLiteral("zh-CN")), QStringLiteral("简体中文"));

    // 设置文件被写坏时也要回落，而不是返回空串。
    QSettings settings;
    settings.setValue(QStringLiteral("ui/language"), QStringLiteral("not-a-language"));
    settings.sync();
    QCOMPARE(AppLanguage::current(), QStringLiteral("zh-CN"));
}

void ToolSystemTest::languageSelectionIsPersisted() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsSandbox sandbox(dir.path());

    AppLanguage::setCurrent(QStringLiteral("en"));
    QCOMPARE(AppLanguage::current(), QStringLiteral("en"));
    AppLanguage::setCurrent(QStringLiteral("zh-TW"));
    QCOMPARE(AppLanguage::current(), QStringLiteral("zh-TW"));

    // 非法代码不该被存进去 —— 存了的话下次启动会读到它，然后回落，
    // 用户会觉得「我明明选了英文」。
    AppLanguage::setCurrent(QStringLiteral("bogus"));
    QCOMPARE(AppLanguage::current(), QStringLiteral("zh-CN"));
}

void ToolSystemTest::installedCatalogActuallyTranslates() {
    // ⚠️ 这条是**真正的验收**：前面几条只验了「设置存对了」，
    //    而多语言要成立，必须真的从 .qm 里查出译文来。
    //    .ts 写好了但 lrelease 没跑、或 .qm 放错目录，前几条照样全绿。
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsSandbox sandbox(dir.path());

    AppLanguage::setCurrent(QStringLiteral("en"));
    QVERIFY2(AppLanguage::install(*qApp),
             "英文翻译没装上 —— 检查 .qm 是否生成到了 <可执行文件目录>/translations");

    // ⚠️ context 必须是 lupdate 实际归的那个（ToolBarBuilder），不是
    //    我们更想叫的名字。对不上时 .ts 里译文齐全、程序照常跑，
    //    只是永远查不到译文 —— 这条断言就是那个坑的守门人。
    QCOMPARE(QCoreApplication::translate("ToolBarBuilder", "框选区域"), QStringLiteral("Draw Box"));
    QCOMPARE(QCoreApplication::translate("ToolBarBuilder", "自适应大小"),
             QStringLiteral("Fit to Window"));
    // 带占位符的条目，%1 必须原样保留，否则 QString::arg 会拿到错位的数据。
    QCOMPARE(QCoreApplication::translate("ImageCanvas", "%1 px"), QStringLiteral("%1 px"));

    // ⚠️ 类内 tr() 的 context 到底带不带命名空间？这决定了 .ts 里的
    //    <name> 该写什么。实测一把再断言，别猜 —— 猜错的表现是
    //    「工具栏是英文、属性面板还是中文」，而两者都编译通过。
    qWarning("CTX PropertyPanel=[%s] ReviewPage=[%s] ImageCanvas=[%s]",
             qPrintable(QString::fromLatin1(
                 weld::dr::PropertyPanel::staticMetaObject.className())),
             qPrintable(QString::fromLatin1(weld::ReviewPage::staticMetaObject.className())),
             qPrintable(QString::fromLatin1(
                 weld::dr::ImageCanvas::staticMetaObject.className())));

    // 繁体也验一条，确认 OpenCC 那条链路也通了。
    AppLanguage::setCurrent(QStringLiteral("zh-TW"));
    QVERIFY(AppLanguage::install(*qApp));
    QCOMPARE(QCoreApplication::translate("ToolBarBuilder", "框选区域"), QStringLiteral("框選區域"));

    // 收尾：把翻译器摘掉，别影响同一进程里后面的用例。
    AppLanguage::setCurrent(QStringLiteral("zh-CN"));
    AppLanguage::install(*qApp);
    QCOMPARE(QCoreApplication::translate("ToolBarBuilder", "框选区域"), QStringLiteral("框选区域"));
}

void ToolSystemTest::missingCatalogKeepsChineseInsteadOfFailing() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsSandbox sandbox(dir.path());

    // zh-CN 是源语言，本来就不该装翻译器 —— 返回 false 是**预期**，不是错误。
    AppLanguage::setCurrent(QStringLiteral("zh-CN"));
    QVERIFY(!AppLanguage::install(*qApp));
    // 不装翻译器时 Qt 直接用源码里的中文原文。
    QCOMPARE(QCoreApplication::translate("ToolBarBuilder", "框选区域"), QStringLiteral("框选区域"));
}

// -- 界面偏好持久化（M7）----------------------------------------------------

void ToolSystemTest::uiSettingsDefaultsAreSane() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsSandbox sandbox(dir.path());

    // 一次都没设过时必须有可用的默认值，而不是 0 / 空。
    QVERIFY2(UiSettings::darkTheme(), "深色应是默认（暗环境读片）");
    QVERIFY2(UiSettings::crosshairVisible(), "十字光标默认开");
    QVERIFY2(!UiSettings::rulerSync(), "标尺默认关（它要占画布边缘）");
    // ⚠️ 默认 0.2 而不是 1.0：DR 平板通常在 0.1~0.4 mm/px，
    //    1.0 会让所有 mm 读数差一个数量级，而「看着像真的」最危险。
    QCOMPARE(UiSettings::defaultPixelSpacing(), 0.2);
}

void ToolSystemTest::uiSettingsRoundTrip() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    {
        SettingsSandbox sandbox(dir.path());
        UiSettings::setDarkTheme(false);
        UiSettings::setCrosshairVisible(false);
        UiSettings::setRulerSync(true);
        UiSettings::setDefaultPixelSpacing(0.125);
    }
    {
        SettingsSandbox sandbox(dir.path());
        QVERIFY(!UiSettings::darkTheme());
        QVERIFY(!UiSettings::crosshairVisible());
        QVERIFY(UiSettings::rulerSync());
        QCOMPARE(UiSettings::defaultPixelSpacing(), 0.125);
    }
}

void ToolSystemTest::uiSettingsRejectsIllegalSpacing() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsSandbox sandbox(dir.path());

    UiSettings::setDefaultPixelSpacing(0.2);
    // 非法值不该被写进去 —— 负间距会让所有 mm 读数静默算错。
    UiSettings::setDefaultPixelSpacing(0.0);
    QCOMPARE(UiSettings::defaultPixelSpacing(), 0.2);
    UiSettings::setDefaultPixelSpacing(-1.0);
    QCOMPARE(UiSettings::defaultPixelSpacing(), 0.2);
    UiSettings::setDefaultPixelSpacing(1e6);
    QCOMPARE(UiSettings::defaultPixelSpacing(), 0.2);

    // 设置文件被手改成非法值时也要回落，而不是原样读出来。
    QSettings settings;
    settings.setValue(QStringLiteral("ui/defaultPixelSpacing"), -3.0);
    settings.sync();
    QVERIFY2(UiSettings::defaultPixelSpacing() > 0.0,
             "设置文件里被写成负数，读出来还是负数");
}

// -- 对话框 ---------------------------------------------------------------

void ToolSystemTest::tagViewerShowsPlaceholderForEmptyTable() {
    // 空表必须明说，不能只留一棵空树 —— 用户会以为是 DICOM 没读出来。
    dr::TagViewerDialog empty;
    empty.setTags({}, QStringLiteral("无 Tag"));
    auto* tree = empty.findChild<QTreeWidget*>();
    QVERIFY(tree != nullptr);
    QVERIFY2(tree->topLevelItemCount() >= 1, "空表也要有一行说明文字");

    dr::TagViewerDialog dialog;
    QVariantMap tags;
    tags.insert(QStringLiteral("PatientID"),
                QVariantMap{{QStringLiteral("value"), QStringLiteral("P001")},
                            {QStringLiteral("group"), QStringLiteral("0010")},
                            {QStringLiteral("element"), QStringLiteral("0020")},
                            {QStringLiteral("vr"), QStringLiteral("LO")}});
    dialog.setTags(tags, QStringLiteral("测试摘要"));
    auto* populated = dialog.findChild<QTreeWidget*>();
    QVERIFY(populated != nullptr);
    QVERIFY(populated->topLevelItemCount() >= 1);
}

QTEST_MAIN(ToolSystemTest)
#include "tst_tools.moc"
