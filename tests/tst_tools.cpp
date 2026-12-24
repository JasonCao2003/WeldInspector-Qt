#include <QtTest>

#include <QAction>
#include <QActionGroup>
#include <QDir>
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
#include "app/paths.h"
#include "app/ui_settings.h"
#include "dr/ui/PropertyPanel.h"
#include "ui/pages/review_page.h"
#include "ui/shortcut_manager.h"

using namespace weld;

namespace {

// 建一张有层次的测试影像（16bit 灰度渐变 + 一个亮斑）
dr::ImageData makeGradient(int width = 128, int height = 96) {
    dr::ImageData image = dr::ImageData::create(width, height);
    for (int y = 0; y < height; ++y) {
        quint16* line = image.mutableScanLine(y);
        if (line == nullptr) continue;
        for (int x = 0; x < width; ++x) {
            int value = 1000 + int(59000.0 * (x + y) / (width + height));
            if (x > width / 3 && x < 2 * width / 3 && y > height / 3 && y < 2 * height / 3) {
                value = std::min(65535, value + 30000);
            }
            line[x] = quint16(value);
        }
    }
    return image;
}

}

class ToolSystemTest : public QObject {
    Q_OBJECT

private slots:
    // 工具分发
    void toolModeSwitchClearsPendingDrag();
    void toolModeNamesAreNotEmpty();


    // 黑度 / 长度
    void densitometerRegionStatisticsAreConsistent();

    // 导出（工具栏「另存为」的实现）
    void formatIsInferredFromExtension();
    void displayImageGoesThroughLut();
    void displayImageBurnsOverlaysAtImageEdges();
    void displayImageBurnOptionsAreIndependent();
    void gray16KeepsOriginalPixelValues();
    void exportWritesBothImageAndJson();
    void exportRefusesNullImage();
    void exportOverwritesExistingFiles();
    void exportLeavesNoPartialFileOnFailure();

    // 工具栏裁剪后的结构
    void rulerIsNotAModeTool();
    void toolbarIconsFollowTheme();

    // 快捷键自定义（M7）
    void shortcutRegisterNeedsStableId();
    void shortcutReservedKeysAreLocked();
    void shortcutConflictsAreDetected();
    void shortcutFactoryDefaultSurvivesOverride();
    void shortcutSettingsRoundTrip();

    // 界面偏好持久化（M7）
    void uiSettingsDefaultsAreSane();
    void uiSettingsRoundTrip();
    void uiSettingsRejectsIllegalSpacing();
    void zoomStepPercentRoundTrip();
    void configuredDataDirIsPersistedAndUsedByCreate();

    // 对话框
    void tagViewerShowsPlaceholderForEmptyTable();
};


void ToolSystemTest::toolModeSwitchClearsPendingDrag() {
    dr::ImageCanvas canvas;
    canvas.setImage(makeGradient());

    QSignalSpy drawn(&canvas, &dr::ImageCanvas::overlayDrawn);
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
    QVERIFY(!meter.isCalibrated());

    meter.calibrateFromImage(image);
    QVERIFY(meter.isCalibrated());
    QVERIFY(meter.isRelative());
    QCOMPARE(meter.referenceSource(), dr::Densitometer::ReferenceSource::kImageMax);

    meter.setReferenceGray(60000.0);
    QVERIFY(!meter.isRelative());
    QCOMPARE(meter.referenceSource(), dr::Densitometer::ReferenceSource::kPunched);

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

    QCOMPARE(meter.measureRegion(image, QRect(-50, -50, 1000, 1000)).count, all.count);
    QCOMPARE(meter.measureRegion(image, QRect(500, 500, 10, 10)).count, quint64(0));

    const double onBright = meter.measure(image.scanLine(32)[32]);
    const double onDark = meter.measure(image.scanLine(0)[0]);
    QVERIFY(!std::isnan(onBright) && !std::isnan(onDark));
    QVERIFY2(onBright < onDark, "亮处黑度必须小于暗处黑度");
}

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
    lut.rebuild(200, 3000);

    const QImage rendered = dr::io::renderDisplayImage(image, lut, {}, false);
    QCOMPARE(rendered.width(), 64);
    QCOMPARE(rendered.height(), 64);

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
    lut.rebuild(65535, 32768);
    lut.setInverted(false);

    dr::DefectOverlay corner;
    corner.cornerA = QPointF(0, 0);
    corner.cornerB = QPointF(30, 20);
    corner.label = QStringLiteral("裂纹");

    const QImage rendered = dr::io::renderDisplayImage(image, lut, {corner}, true);
    QCOMPARE(rendered.size(), QSize(64, 64));

    bool foundLabelPixels = false;
    for (int y = 24; y < 40 && !foundLabelPixels; ++y) {
        for (int x = 0; x < 64; ++x) {
            const QColor color = rendered.pixelColor(x, y);
            if (color.lightness() < 128) {
                foundLabelPixels = true;
                break;
            }
        }
    }
    QVERIFY2(foundLabelPixels, "贴左上角的缺陷标签没有画进图内");
}

void ToolSystemTest::displayImageBurnOptionsAreIndependent() {
    dr::ImageData image = dr::ImageData::create(64, 64);
    for (int y = 0; y < 64; ++y) {
        quint16* line = image.mutableScanLine(y);
        if (line == nullptr) continue;
        for (int x = 0; x < 64; ++x) line[x] = 65535;
    }
    dr::WindowLevelLut lut;
    lut.rebuild(65535, 32768);
    lut.setInverted(false);

    dr::DefectOverlay box;
    box.cornerA = QPointF(10, 30);
    box.cornerB = QPointF(50, 50);
    box.label = QStringLiteral("裂纹");

    auto hasDarkPixels = [](const QImage& img) {
        for (int y = 6; y < 29; ++y) {
            for (int x = 0; x < img.width(); ++x) {
                if (img.pixelColor(x, y).lightness() < 128) return true;
            }
        }
        return false;
    };

    const QImage withText = dr::io::renderDisplayImage(image, lut, {box}, true, -1, true);
    QVERIFY2(hasDarkPixels(withText), "开启文字时框上沿应出现类别标签");

    const QImage withoutText = dr::io::renderDisplayImage(image, lut, {box}, true, -1, false);
    QVERIFY2(!hasDarkPixels(withoutText), "关掉文字后框上沿仍出现标签");

    const QImage plain = dr::io::renderDisplayImage(image, lut, {}, false);
    const QImage notBurned = dr::io::renderDisplayImage(image, lut, {box}, false, -1, true);
    QCOMPARE(notBurned, plain);
}

void ToolSystemTest::gray16KeepsOriginalPixelValues() {
    const dr::ImageData image = makeGradient(48, 32);
    const QImage rendered = dr::io::renderGray16(image);

    QCOMPARE(rendered.size(), QSize(48, 32));
    QCOMPARE(rendered.format(), QImage::Format_Grayscale16);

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

    QCOMPARE(dr::io::exportImageFileName(base, options.format),
             QFileInfo(result.imagePath).fileName());

    QImage readBack(result.imagePath);
    QVERIFY2(!readBack.isNull(), "导出的 PNG 读不回来 —— 文件是坏的");
    QCOMPARE(readBack.size(), rendered.size());

    QFile jsonFile(result.jsonPath);
    QVERIFY(jsonFile.open(QIODevice::ReadOnly));
    const QJsonDocument document = QJsonDocument::fromJson(jsonFile.readAll());
    jsonFile.close();
    QVERIFY2(!document.isNull(), "导出的 JSON 不是合法 JSON");
    QVERIFY(document.isObject());
    QVERIFY2(document.object().contains(QStringLiteral("shapes")),
             "导出的 JSON 缺少 labelme 的 shapes 字段");
    QCOMPARE(document.object().value(QStringLiteral("imageWidth")).toInt(), 64);

    const QVector<LabelmeShape> shapes = readLabelme(result.jsonPath);
    QCOMPARE(shapes.size(), 1);
    QCOMPARE(shapes.first().label, QStringLiteral("未熔合"));
    QCOMPARE(shapes.first().xMin, 10.0);
    QCOMPARE(shapes.first().yMin, 10.0);
    QCOMPARE(shapes.first().xMax, 40.0);
    QCOMPARE(shapes.first().yMax, 35.0);

    const dr::io::ExportResult noSuffix =
        dr::io::exportImageAndJson(QDir(dir.path()).filePath(QStringLiteral("case2")), options,
                                   rendered, json);
    QVERIFY2(noSuffix.ok, qPrintable(noSuffix.error));
    QVERIFY(noSuffix.imagePath.endsWith(QStringLiteral(".png")));

    const dr::io::ExportResult wrongSuffix = dr::io::exportImageAndJson(
        QDir(dir.path()).filePath(QStringLiteral("case3.jpg")), options, rendered, json);
    QVERIFY2(wrongSuffix.ok, qPrintable(wrongSuffix.error));
    QCOMPARE(QFileInfo(wrongSuffix.imagePath).fileName(), QStringLiteral("case3.png"));
    QCOMPARE(dr::io::exportImageFileName(QDir(dir.path()).filePath(QStringLiteral("case3.jpg")),
                                         options.format),
             QStringLiteral("case3.png"));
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
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 0);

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

    QFile json(base + QStringLiteral(".json"));
    QVERIFY(json.open(QIODevice::ReadOnly));
    const QByteArray content = json.readAll();
    json.close();
    QVERIFY2(content.contains("more"), "第二次导出没有覆盖旧文件");

    for (const QString& name : QDir(dir.path()).entryList(QDir::Files)) {
        QVERIFY2(!name.endsWith(QStringLiteral(".part")),
                 qPrintable(QStringLiteral("留下了临时文件 %1").arg(name)));
    }
}

void ToolSystemTest::exportLeavesNoPartialFileOnFailure() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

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


void ToolSystemTest::rulerIsNotAModeTool() {
    QWidget owner;
    dr::ToolBarBuilder::Actions actions;
    const QList<QToolBar*> bars = dr::ToolBarBuilder::build(&owner, &owner, &actions);
    QCOMPARE(bars.size(), 1);

    QVERIFY(actions.tool.ruler != nullptr);
    QVERIFY(actions.tool.ruler->isCheckable());

    QCOMPARE(actions.toolGroup->actions().size(), 3);
    QVERIFY(actions.toolGroup->actions().contains(actions.tool.ruler));
    QVERIFY(actions.toolGroup->actions().contains(actions.tool.reviewBox));
    QVERIFY(actions.toolGroup->actions().contains(actions.tool.pan));
    QVERIFY(actions.tool.reviewBox->isChecked());

    QCOMPARE(actions.view.count(), 10);
    QCOMPARE(actions.tool.count(), 3);
    QCOMPARE(actions.count(), 13);

    QSet<QString> iconKeys;
    for (QAction* action : bars.at(0)->actions()) {
        if (action->isSeparator()) continue;
        QVERIFY2(!action->icon().isNull(),
                 qPrintable(QStringLiteral("动作「%1」没有图标").arg(action->text())));
        const QImage image = action->icon().pixmap(24, 24).toImage();
        QVERIFY2(!image.isNull(), "图标取不出 pixmap");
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
    QCOMPARE(iconKeys.size(), 13);
}

void ToolSystemTest::toolbarIconsFollowTheme() {
    QWidget darkOwner;
    QPalette darkPalette = darkOwner.palette();
    darkPalette.setColor(QPalette::ButtonText, QColor(0xD4, 0xD4, 0xD4));
    darkOwner.setPalette(darkPalette);

    dr::ToolBarBuilder::Actions actions;
    const QList<QToolBar*> bars = dr::ToolBarBuilder::build(&darkOwner, &darkOwner, &actions);
    QVERIFY(!bars.isEmpty());
    QToolBar* bar = bars.first();

    QAction* fit = actions.view.fitInView;
    QVERIFY(fit != nullptr);
    const QImage before = fit->icon().pixmap(24, 24).toImage();
    QVERIFY(!before.isNull());

    QWidget lightOwner;
    QPalette lightPalette = lightOwner.palette();
    lightPalette.setColor(QPalette::ButtonText, QColor(0x1E, 0x1E, 0x1E));
    lightOwner.setPalette(lightPalette);

    dr::ToolBarBuilder::refreshIcons(bar, &lightOwner);
    const QImage after = fit->icon().pixmap(24, 24).toImage();
    QVERIFY2(before != after, "切主题后工具栏图标没有重画（仍用旧调色板颜色）");
}


namespace {

class SettingsSandbox {
public:
    explicit SettingsSandbox(const QString& dir) {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir);
        QCoreApplication::setOrganizationName(QStringLiteral("WeldInspectorTest"));
        QCoreApplication::setApplicationName(QStringLiteral("shortcut_test"));
    }
    // 析构里不能 clear()
    ~SettingsSandbox() = default;
};

// 造一个带 id 与快捷键的动作
QAction* makeAction(QObject* parent, const QString& id, const QKeySequence& sequence) {
    auto* action = new QAction(parent);
    action->setObjectName(id);
    action->setText(id);
    action->setShortcut(sequence);
    return action;
}

}

void ToolSystemTest::shortcutRegisterNeedsStableId() {
    QObject owner;
    ShortcutManager manager;

    auto* nameless = makeAction(&owner, QString(), QKeySequence(QStringLiteral("Ctrl+A")));
    QVERIFY2(!manager.registerAction(nameless), "没有 objectName 的动作不该注册成功");

    QVERIFY(manager.registerAction(
        makeAction(&owner, QStringLiteral("Good"), QKeySequence(QStringLiteral("Ctrl+B")))));
    QVERIFY(manager.actionIds().contains(QStringLiteral("Good")));
    auto* duplicate = makeAction(&owner, QStringLiteral("Good"),
                                 QKeySequence(QStringLiteral("Ctrl+Z")));
    QVERIFY(!manager.registerAction(duplicate));
    QCOMPARE(manager.defaultSequence(QStringLiteral("Good")),
             QKeySequence(QStringLiteral("Ctrl+B")));
}

void ToolSystemTest::shortcutReservedKeysAreLocked() {
    QObject owner;
    ShortcutManager manager;

    auto* cancel = makeAction(&owner, QStringLiteral("Cancel"), QKeySequence(Qt::Key_Escape));
    QVERIFY(manager.registerAction(cancel));
    QVERIFY2(!manager.isCustomizable(QStringLiteral("Cancel")), "Esc 不该允许自定义");
    QVERIFY2(!manager.setSequence(QStringLiteral("Cancel"),
                                  QKeySequence(QStringLiteral("Ctrl+K"))),
             "保留键被改掉了");

    auto* pan = makeAction(&owner, QStringLiteral("Pan"), QKeySequence(Qt::Key_Space));
    QVERIFY(manager.registerAction(pan));
    QVERIFY(!manager.isCustomizable(QStringLiteral("Pan")));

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
    auto* unbound = makeAction(&owner, QStringLiteral("Unbound"), QKeySequence());
    unbound->setText(QStringLiteral("没绑定"));

    for (QAction* action : {first, second, third, unbound}) {
        QVERIFY(manager.registerAction(action));
    }

    const QHash<QString, QStringList> conflicts = manager.conflicts();
    QCOMPARE(conflicts.size(), 2);
    QVERIFY(conflicts.contains(QStringLiteral("First")));
    QVERIFY(conflicts.contains(QStringLiteral("Second")));
    QVERIFY(!conflicts.contains(QStringLiteral("Third")));
    QVERIFY(!conflicts.contains(QStringLiteral("Unbound")));
    QVERIFY(conflicts.value(QStringLiteral("First")).contains(QStringLiteral("第二个")));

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
        QCOMPARE(manager.current(QStringLiteral("Fit")),
                 QKeySequence(QStringLiteral("Ctrl+0")));
    }

    {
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


void ToolSystemTest::uiSettingsDefaultsAreSane() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsSandbox sandbox(dir.path());

    QVERIFY2(UiSettings::darkTheme(), "深色应是默认（暗环境读片）");
    QVERIFY2(UiSettings::crosshairVisible(), "十字光标默认开");
    QVERIFY2(!UiSettings::rulerSync(), "标尺默认关（它要占画布边缘）");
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
    UiSettings::setDefaultPixelSpacing(0.0);
    QCOMPARE(UiSettings::defaultPixelSpacing(), 0.2);
    UiSettings::setDefaultPixelSpacing(-1.0);
    QCOMPARE(UiSettings::defaultPixelSpacing(), 0.2);
    UiSettings::setDefaultPixelSpacing(1e6);
    QCOMPARE(UiSettings::defaultPixelSpacing(), 0.2);

    QSettings settings;
    settings.setValue(QStringLiteral("ui/defaultPixelSpacing"), -3.0);
    settings.sync();
    QVERIFY2(UiSettings::defaultPixelSpacing() > 0.0,
             "设置文件里被写成负数，读出来还是负数");
}

void ToolSystemTest::zoomStepPercentRoundTrip() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsSandbox sandbox(dir.path());

    QCOMPARE(UiSettings::zoomStepPercent(), 15);
    UiSettings::setZoomStepPercent(40);
    QCOMPARE(UiSettings::zoomStepPercent(), 40);

    UiSettings::setZoomStepPercent(1);
    QCOMPARE(UiSettings::zoomStepPercent(), 40);
    UiSettings::setZoomStepPercent(1000);
    QCOMPARE(UiSettings::zoomStepPercent(), 40);
}

void ToolSystemTest::configuredDataDirIsPersistedAndUsedByCreate() {
    QTemporaryDir sandboxDir;
    QTemporaryDir dataDir;
    QVERIFY(sandboxDir.isValid());
    QVERIFY(dataDir.isValid());

    {
        SettingsSandbox sandbox(sandboxDir.path());
        AppPaths::setConfiguredDataDir(dataDir.path());
        QCOMPARE(AppPaths::configuredDataDir(), QDir(dataDir.path()).absolutePath());
    }
    {
        SettingsSandbox sandbox(sandboxDir.path());
        const AppPaths paths = AppPaths::create();
        QCOMPARE(QDir(paths.dataDir).absolutePath(), QDir(dataDir.path()).absolutePath());
        QVERIFY(QDir(paths.imagesDir()).exists());

        AppPaths::setConfiguredDataDir(QString());
    }
    {
        SettingsSandbox sandbox(sandboxDir.path());
        QVERIFY2(AppPaths::configuredDataDir().isEmpty(), "清除后不该还留着旧值");
    }
}


void ToolSystemTest::tagViewerShowsPlaceholderForEmptyTable() {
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
