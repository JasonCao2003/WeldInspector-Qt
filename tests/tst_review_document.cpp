#include <QtTest>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include "core/labelme_json.h"
#include "core/review_document.h"

using namespace weld;

namespace {

// 造一份「什么字段都填满」的文档
ReviewDocument makeFullDocument() {
    ReviewDocument document;
    document.imagePath = QStringLiteral("458_A13_A_RI_8-01.dcm");
    document.width = 2048;
    document.height = 1536;
    document.bitDepth = 16;

    document.spacing.x = 0.2;
    document.spacing.y = 0.18;
    document.spacing.unit = QStringLiteral("mm");
    document.spacing.calibrated = true;

    document.form.standard = QStringLiteral("NB/T 47013.2-2015");
    document.form.location = QStringLiteral("74.99");
    document.form.verdict = QStringLiteral("不合格");
    document.form.qualityGrade = QStringLiteral("III");
    document.form.remarkOption = QStringLiteral("需复检");
    document.form.remark = QStringLiteral("建议焊后超声检测");

    document.view.zoom = 2.88;
    document.view.windowWidth = 55535;
    document.view.windowLevel = 32768;
    document.view.rotation = 3;
    document.view.hFlip = true;
    document.view.vFlip = false;
    document.view.inverted = true;

    ReviewShape first;
    first.id = 7;
    first.type = QStringLiteral("rect");
    first.label = QStringLiteral("未熔合");
    first.quality = QStringLiteral("II");
    first.isRuler = false;
    first.xMin = 512.0;
    first.yMin = 640.0;
    first.xMax = 680.5;
    first.yMax = 800.25;
    first.quantityParam = QStringLiteral("长度");
    first.quantityValue = 12.5;
    first.quantityUnit = QStringLiteral("mm");
    first.flags = QVariantMap{{QStringLiteral("confidence"), 0.93},
                              {QStringLiteral("severity_level"), 2},
                              {QStringLiteral("is_over_limit"), true},
                              {QStringLiteral("source"), QStringLiteral("AI")}};
    document.shapes.append(first);

    ReviewShape ruler;
    ruler.id = 8;
    ruler.type = QStringLiteral("ruler");
    ruler.label = QStringLiteral("100mm 标尺");
    ruler.isRuler = true;
    ruler.xMin = 10.0;
    ruler.yMin = 10.0;
    ruler.xMax = 510.0;
    ruler.yMax = 10.0;
    document.shapes.append(ruler);

    return document;
}

}

class ReviewDocumentTest : public QObject {
    Q_OBJECT

private slots:
    // 验收标准
    void roundTripIsFieldByFieldEqual();
    void roundTripSurvivesTwoGenerations();
    void writtenVersionIsCurrent();

    // labelme 兼容
    void outputIsStillReadableAsLabelme();

    // 容错（Prompt §5.7：缺字段要能容错加载并给警告，不能崩）
    void missingFieldsLoadWithWarnings();
    void emptyObjectDoesNotCrash();
    void versionMismatchLoadsInCompatibilityMode();
    void illegalPixelSpacingFallsBack();
    void brokenShapesAreSkippedAndCounted();
    void nonObjectTopLevelIsRejected();
    void brokenJsonIsRejectedWithPosition();

    // 写盘
    void writeToBadDirectoryFailsWithoutFile();
    void writeCreatesMissingDirectories();
    void overwriteReplacesOldContent();

    // 边界
    void rotationIsNormalizedIntoRange();
    void emptyDocumentRoundTrips();
};


void ReviewDocumentTest::roundTripIsFieldByFieldEqual() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const ReviewDocument original = makeFullDocument();
    const QString path = dir.filePath(QStringLiteral("case.json"));
    QCOMPARE(writeReviewDocument(original, path), QFileInfo(path).absoluteFilePath());

    ReviewDocument loaded;
    QVERIFY2(readReviewDocument(path, &loaded), "读回失败");
    QVERIFY2(loaded.warnings.isEmpty(),
             qPrintable(QStringLiteral("干净文件不该有告警：%1")
                            .arg(loaded.warnings.join(QStringLiteral(" / ")))));

    QVERIFY2(loaded == original,
             "round-trip 后文档不相等 —— 有字段在读写中丢失或被改写");

    QCOMPARE(loaded.imagePath, original.imagePath);
    QCOMPARE(loaded.width, original.width);
    QCOMPARE(loaded.height, original.height);
    QCOMPARE(loaded.bitDepth, original.bitDepth);
    QVERIFY(loaded.spacing == original.spacing);
    QVERIFY(loaded.form == original.form);
    QVERIFY(loaded.view == original.view);
    QCOMPARE(loaded.shapes.size(), original.shapes.size());
    for (int i = 0; i < original.shapes.size(); ++i) {
        QVERIFY2(loaded.shapes.at(i) == original.shapes.at(i),
                 qPrintable(QStringLiteral("第 %1 条标注不相等").arg(i)));
    }
}

void ReviewDocumentTest::roundTripSurvivesTwoGenerations() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const ReviewDocument first = makeFullDocument();
    const QString pathA = dir.filePath(QStringLiteral("a.json"));
    const QString pathB = dir.filePath(QStringLiteral("b.json"));

    QVERIFY(!writeReviewDocument(first, pathA).isEmpty());
    ReviewDocument second;
    QVERIFY(readReviewDocument(pathA, &second));
    QVERIFY(!writeReviewDocument(second, pathB).isEmpty());
    ReviewDocument third;
    QVERIFY(readReviewDocument(pathB, &third));

    QVERIFY2(third == second, "第二代与第一代不一致 —— write→read 有累积漂移");
}

void ReviewDocumentTest::writtenVersionIsCurrent() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const ReviewDocument original = makeFullDocument();
    QVERIFY(original.version.isEmpty());

    const QString path = dir.filePath(QStringLiteral("v.json"));
    QVERIFY(!writeReviewDocument(original, path).isEmpty());

    ReviewDocument loaded;
    QVERIFY(readReviewDocument(path, &loaded));
    QCOMPARE(loaded.version, QString::fromLatin1(kReviewSchemaVersion));
    QVERIFY(loaded.warnings.isEmpty());
}


void ReviewDocumentTest::outputIsStillReadableAsLabelme() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const ReviewDocument original = makeFullDocument();
    const QString path = dir.filePath(QStringLiteral("compat.json"));
    QVERIFY(!writeReviewDocument(original, path).isEmpty());

    const QVector<LabelmeShape> shapes = readLabelme(path);
    QCOMPARE(shapes.size(), original.shapes.size());
    QCOMPARE(shapes.at(0).label, QStringLiteral("未熔合"));
    QCOMPARE(shapes.at(0).xMin, 512.0);
    QCOMPARE(shapes.at(0).yMin, 640.0);
    QCOMPARE(shapes.at(0).xMax, 680.5);
    QCOMPARE(shapes.at(0).yMax, 800.25);
    QCOMPARE(shapes.at(0).flags.value(QStringLiteral("confidence")).toDouble(), 0.93);
    QCOMPARE(shapes.at(0).flags.value(QStringLiteral("source")).toString(),
             QStringLiteral("AI"));

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject payload = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    for (const QString& key : {QStringLiteral("version"), QStringLiteral("flags"),
                               QStringLiteral("shapes"), QStringLiteral("imagePath"),
                               QStringLiteral("imageData"), QStringLiteral("imageHeight"),
                               QStringLiteral("imageWidth")}) {
        QVERIFY2(payload.contains(key),
                 qPrintable(QStringLiteral("缺少 labelme 原生字段 %1").arg(key)));
    }

    const QJsonArray shapeArray = payload.value(QStringLiteral("shapes")).toArray();
    QVERIFY(!shapeArray.isEmpty());
    const QJsonObject shapeObject = shapeArray.at(0).toObject();
    const QJsonObject shapeFlags = shapeObject.value(QStringLiteral("flags")).toObject();
    for (auto it = shapeFlags.constBegin(); it != shapeFlags.constEnd(); ++it) {
        QVERIFY2(it.value().isBool(),
                 qPrintable(QStringLiteral("flags 里混入了非布尔值：%1").arg(it.key())));
    }
    QCOMPARE(shapeFlags.value(QStringLiteral("is_over_limit")).toBool(), true);
    QVERIFY2(shapeObject.contains(QStringLiteral("weld")), "非布尔元数据应放在 weld 里");
    QCOMPARE(shapeObject.value(QStringLiteral("weld")).toObject().value(QStringLiteral("source")).toString(),
             QStringLiteral("AI"));
}


void ReviewDocumentTest::missingFieldsLoadWithWarnings() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    QJsonObject shape;
    shape.insert(QStringLiteral("label"), QStringLiteral("气孔"));
    QJsonArray points;
    points.append(QJsonArray{100.0, 200.0});
    points.append(QJsonArray{140.0, 260.0});
    shape.insert(QStringLiteral("points"), points);
    shape.insert(QStringLiteral("shape_type"), QStringLiteral("rectangle"));

    QJsonObject payload;
    payload.insert(QStringLiteral("shapes"), QJsonArray{shape});

    const QString path = dir.filePath(QStringLiteral("minimal.json"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QJsonDocument(payload).toJson());
    file.close();

    ReviewDocument loaded;
    QVERIFY2(readReviewDocument(path, &loaded), "缺字段不该导致加载失败");

    QCOMPARE(loaded.shapes.size(), 1);
    QCOMPARE(loaded.shapes.at(0).label, QStringLiteral("气孔"));
    QCOMPARE(loaded.shapes.at(0).xMin, 100.0);
    QVERIFY(loaded.shapes.at(0).id > 0);
    QCOMPARE(loaded.bitDepth, 16);
    QVERIFY(!loaded.spacing.calibrated);
    QCOMPARE(loaded.spacing.x, 1.0);

    QVERIFY2(!loaded.warnings.isEmpty(), "缺字段却一条告警都没有");
    const QString joined = loaded.warnings.join(QStringLiteral(" "));
    QVERIFY(joined.contains(QStringLiteral("version")));
    QVERIFY(joined.contains(QStringLiteral("尺寸")) || joined.contains(QStringLiteral("imageWidth")));
}

void ReviewDocumentTest::emptyObjectDoesNotCrash() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = dir.filePath(QStringLiteral("empty.json"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("{}");
    file.close();

    ReviewDocument loaded;
    QVERIFY(readReviewDocument(path, &loaded));
    QVERIFY(loaded.shapes.isEmpty());
    QVERIFY(!loaded.warnings.isEmpty());
}

void ReviewDocumentTest::versionMismatchLoadsInCompatibilityMode() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    ReviewDocument future = makeFullDocument();
    const QString path = dir.filePath(QStringLiteral("future.json"));
    QJsonObject payload = buildReviewDocument(future);
    payload.insert(QStringLiteral("version"), QStringLiteral("9.9"));
    payload.insert(QStringLiteral("somethingNew"), QStringLiteral("忽略我"));

    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QJsonDocument(payload).toJson());
    file.close();

    ReviewDocument loaded;
    QVERIFY2(readReviewDocument(path, &loaded), "版本不符不该拒绝加载");
    QCOMPARE(loaded.shapes.size(), future.shapes.size());
    QCOMPARE(loaded.form.standard, future.form.standard);
    QCOMPARE(loaded.view.rotation, future.view.rotation);
    QVERIFY2(loaded.warnings.join(QStringLiteral(" ")).contains(QStringLiteral("9.9")),
             "版本不符时没有告知用户");
}

void ReviewDocumentTest::illegalPixelSpacingFallsBack() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    QJsonObject payload;
    payload.insert(QStringLiteral("imageWidth"), 100);
    payload.insert(QStringLiteral("imageHeight"), 100);
    payload.insert(QStringLiteral("pixelSpacing"),
                   QJsonObject{{QStringLiteral("x"), 0.0},
                               {QStringLiteral("y"), -0.5},
                               {QStringLiteral("calibrated"), true}});
    payload.insert(QStringLiteral("shapes"), QJsonArray{});

    const QString path = dir.filePath(QStringLiteral("bad_spacing.json"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QJsonDocument(payload).toJson());
    file.close();

    ReviewDocument loaded;
    QVERIFY(readReviewDocument(path, &loaded));
    QVERIFY2(loaded.spacing.x > 0.0 && loaded.spacing.y > 0.0,
             "非法间距没有被兜底 —— mm 读数会算成 0 或负数");
    QVERIFY2(!loaded.spacing.calibrated, "兜底之后不该仍标成「已标定」");
    QVERIFY(loaded.warnings.join(QStringLiteral(" ")).contains(QStringLiteral("间距")));
}

void ReviewDocumentTest::brokenShapesAreSkippedAndCounted() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    QJsonArray shapes;
    shapes.append(QJsonObject{
        {QStringLiteral("label"), QStringLiteral("好框")},
        {QStringLiteral("points"), QJsonArray{QJsonArray{1.0, 2.0}, QJsonArray{3.0, 4.0}}},
        {QStringLiteral("shape_type"), QStringLiteral("rectangle")}});
    shapes.append(QJsonObject{
        {QStringLiteral("label"), QStringLiteral("缺点")},
        {QStringLiteral("points"), QJsonArray{QJsonArray{1.0, 2.0}}}});
    shapes.append(QJsonObject{
        {QStringLiteral("label"), QStringLiteral("坏坐标")},
        {QStringLiteral("points"),
         QJsonArray{QJsonArray{QStringLiteral("x"), 2.0}, QJsonArray{3.0, 4.0}}}});
    shapes.append(QStringLiteral("我不是对象"));
    shapes.append(QJsonObject{
        {QStringLiteral("label"), QStringLiteral("好框二")},
        {QStringLiteral("points"), QJsonArray{QJsonArray{5.0, 6.0}, QJsonArray{7.0, 8.0}}},
        {QStringLiteral("shape_type"), QStringLiteral("rectangle")}});

    QJsonObject payload;
    payload.insert(QStringLiteral("shapes"), shapes);
    const QString path = dir.filePath(QStringLiteral("broken.json"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QJsonDocument(payload).toJson());
    file.close();

    ReviewDocument loaded;
    QVERIFY2(readReviewDocument(path, &loaded), "个别坏标注不该导致整份文件读不了");
    QCOMPARE(loaded.shapes.size(), 2);
    QCOMPARE(loaded.shapes.at(0).label, QStringLiteral("好框"));
    QCOMPARE(loaded.shapes.at(1).label, QStringLiteral("好框二"));

    QVERIFY2(loaded.warnings.join(QStringLiteral(" ")).contains(QStringLiteral("跳过")),
             "跳过了坏标注却没有告知条数");
}

void ReviewDocumentTest::nonObjectTopLevelIsRejected() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = dir.filePath(QStringLiteral("array.json"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("[1, 2, 3]");
    file.close();

    ReviewDocument loaded;
    QVERIFY2(!readReviewDocument(path, &loaded), "顶层是数组应判为失败");
    QVERIFY(!loaded.warnings.isEmpty());
}

void ReviewDocumentTest::brokenJsonIsRejectedWithPosition() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = dir.filePath(QStringLiteral("bad.json"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("{\"shapes\": [ }");
    file.close();

    ReviewDocument loaded;
    QVERIFY(!readReviewDocument(path, &loaded));
    QVERIFY2(loaded.warnings.join(QStringLiteral(" ")).contains(QStringLiteral("字节")),
             "JSON 解析失败的告警里没有位置信息");

    ReviewDocument missing;
    QVERIFY(!readReviewDocument(dir.filePath(QStringLiteral("nope.json")), &missing));
    QVERIFY(!missing.warnings.isEmpty());
}


void ReviewDocumentTest::writeToBadDirectoryFailsWithoutFile() {
    const ReviewDocument document = makeFullDocument();
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString blocker = dir.filePath(QStringLiteral("blocker"));
    {
        QFile file(blocker);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
    }
    const QString path = blocker + QStringLiteral("/out.json");
    const QString result = writeReviewDocument(document, path);
    QVERIFY2(result.isEmpty(), "不可写的父路径竟然返回了成功");
    QVERIFY2(!QFileInfo::exists(path), "失败时不该留下文件");

    QVERIFY(writeReviewDocument(document, QStringLiteral("  ")).isEmpty());
}

void ReviewDocumentTest::writeCreatesMissingDirectories() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path =
        dir.filePath(QStringLiteral("a/b/c/deep.json"));
    QVERIFY2(!writeReviewDocument(makeFullDocument(), path).isEmpty(),
             "应该自动建出缺失的目录层级");
    QVERIFY(QFileInfo::exists(path));
}

void ReviewDocumentTest::overwriteReplacesOldContent() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("again.json"));

    ReviewDocument first = makeFullDocument();
    QVERIFY(!writeReviewDocument(first, path).isEmpty());

    ReviewDocument second;
    second.width = 64;
    second.height = 32;
    second.form.remark = QStringLiteral("第二版");
    QVERIFY(!writeReviewDocument(second, path).isEmpty());

    ReviewDocument loaded;
    QVERIFY(readReviewDocument(path, &loaded));
    QCOMPARE(loaded.width, 64);
    QCOMPARE(loaded.form.remark, QStringLiteral("第二版"));
    QVERIFY2(loaded.shapes.isEmpty(), "旧文件的内容没有被覆盖干净");

    for (const QString& name : QDir(dir.path()).entryList(QDir::Files)) {
        QVERIFY2(!name.endsWith(QStringLiteral(".part")),
                 qPrintable(QStringLiteral("留下了临时文件 %1").arg(name)));
    }
}


void ReviewDocumentTest::rotationIsNormalizedIntoRange() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    QJsonObject payload = buildReviewDocument(makeFullDocument());
    payload.insert(QStringLiteral("viewState"),
                   QJsonObject{{QStringLiteral("rotation"), 7},
                               {QStringLiteral("zoom"), 1.0},
                               {QStringLiteral("windowWidth"), 100},
                               {QStringLiteral("windowLevel"), 50}});

    const QString path = dir.filePath(QStringLiteral("rot.json"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QJsonDocument(payload).toJson());
    file.close();

    ReviewDocument loaded;
    QVERIFY(readReviewDocument(path, &loaded));
    QCOMPARE(loaded.view.rotation, 3);

    QJsonObject zero = buildReviewDocument(makeFullDocument());
    zero.insert(QStringLiteral("viewState"), QJsonObject{{QStringLiteral("zoom"), 0.0}});
    const QString zeroPath = dir.filePath(QStringLiteral("zoom0.json"));
    QFile zeroFile(zeroPath);
    QVERIFY(zeroFile.open(QIODevice::WriteOnly));
    zeroFile.write(QJsonDocument(zero).toJson());
    zeroFile.close();

    ReviewDocument zeroLoaded;
    QVERIFY(readReviewDocument(zeroPath, &zeroLoaded));
    QCOMPARE(zeroLoaded.view.zoom, 1.0);
    QVERIFY(zeroLoaded.warnings.join(QStringLiteral(" ")).contains(QStringLiteral("缩放")));
}

void ReviewDocumentTest::emptyDocumentRoundTrips() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    ReviewDocument empty;
    const QString path = dir.filePath(QStringLiteral("blank.json"));
    QVERIFY(!writeReviewDocument(empty, path).isEmpty());

    ReviewDocument loaded;
    QVERIFY(readReviewDocument(path, &loaded));
    QVERIFY(loaded == empty);
    QVERIFY(loaded.shapes.isEmpty());
}

QTEST_MAIN(ReviewDocumentTest)
#include "tst_review_document.moc"