// 评定文档（labelme 兼容 + 评片扩展）的读写测试。
//
// 这是 **M5 的验收标准**：`save → load` 后逐字段相等。之所以单开一个文件
// 而不是塞进 tst_core，是因为 round-trip 要覆盖的不是某一个函数，而是
// 整份 schema（几何 + 评片表单 + 视图状态 + 像素间距 + 每条标注的定量），
// 字段漏迁一个就少一根柱子，混在别的用例里很容易没人看。
//
// 另有一条同样重要的不变量：**输出的 JSON 必须仍是合法 labelme 文件**。
// 评片扩展字段是挂在旁边的键，不是替换 —— 否则 labelme 打不开我们的文件，
// 而「沿用 labelme 架构」是这个项目的前提。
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

/// 造一份「什么字段都填满」的文档。
///
/// ⚠️ 刻意把每个可选字段都设成**非默认值**：留空的话，即使读写实现把
///    某个字段整个漏掉，round-trip 也照样相等 —— 测试会假通过。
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
    ruler.yMax = 10.0;  ///< 退化成一个点也行，标尺本来就是线段
    document.shapes.append(ruler);

    return document;
}

}  // namespace

class ReviewDocumentTest : public QObject {
    Q_OBJECT

private slots:
    // -- 验收标准 -----------------------------------------------------------
    void roundTripIsFieldByFieldEqual();
    void roundTripSurvivesTwoGenerations();
    void writtenVersionIsCurrent();

    // -- labelme 兼容 -------------------------------------------------------
    void outputIsStillReadableAsLabelme();

    // -- 容错（Prompt §5.7：缺字段要能容错加载并给警告，不能崩）------------
    void missingFieldsLoadWithWarnings();
    void emptyObjectDoesNotCrash();
    void versionMismatchLoadsInCompatibilityMode();
    void illegalPixelSpacingFallsBack();
    void brokenShapesAreSkippedAndCounted();
    void nonObjectTopLevelIsRejected();
    void brokenJsonIsRejectedWithPosition();

    // -- 写盘 ---------------------------------------------------------------
    void writeToBadDirectoryFailsWithoutFile();
    void writeCreatesMissingDirectories();
    void overwriteReplacesOldContent();

    // -- 边界 ---------------------------------------------------------------
    void rotationIsNormalizedIntoRange();
    void emptyDocumentRoundTrips();
};

// -- 验收标准 -------------------------------------------------------------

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

    // ⚠️ 逐字段比，而不是比整份 JSON 文本 —— 文本比对会被键顺序、
    //    浮点格式化位数这类无关差异噎住，而真正丢字段时反而可能碰巧相等。
    QVERIFY2(loaded == original,
             "round-trip 后文档不相等 —— 有字段在读写中丢失或被改写");

    // 逐段再比一次，失败时能直接看出是**哪一块**丢了。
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

    // save → load → save → load。第二代必须与第一代**完全一致** ——
    // 一次往返能对上、两次往返开始漂移，是「默认值顶替了缺失值」的典型症状。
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
    // 输入文档的 version 留空，写盘后必须被填成当前 schema 版本。
    QVERIFY(original.version.isEmpty());

    const QString path = dir.filePath(QStringLiteral("v.json"));
    QVERIFY(!writeReviewDocument(original, path).isEmpty());

    ReviewDocument loaded;
    QVERIFY(readReviewDocument(path, &loaded));
    QCOMPARE(loaded.version, QString::fromLatin1(kReviewSchemaVersion));
    // 版本号写对了就不会产生「版本不符」告警。
    QVERIFY(loaded.warnings.isEmpty());
}

// -- labelme 兼容 ---------------------------------------------------------

void ReviewDocumentTest::outputIsStillReadableAsLabelme() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const ReviewDocument original = makeFullDocument();
    const QString path = dir.filePath(QStringLiteral("compat.json"));
    QVERIFY(!writeReviewDocument(original, path).isEmpty());

    // ⚠️ 这条是「沿用 labelme 架构」这个前提的守门人。
    //    扩展字段一旦改成**替换**原生字段（例如把 points 换成 x_min/y_min），
    //    labelme 就打不开我们的文件了，而 readLabelme 也会读不出框 ——
    //    那条路径正是 AI 检测结果的导入导出在用的。
    const QVector<LabelmeShape> shapes = readLabelme(path);
    QCOMPARE(shapes.size(), original.shapes.size());
    QCOMPARE(shapes.at(0).label, QStringLiteral("未熔合"));
    QCOMPARE(shapes.at(0).xMin, 512.0);
    QCOMPARE(shapes.at(0).yMin, 640.0);
    QCOMPARE(shapes.at(0).xMax, 680.5);
    QCOMPARE(shapes.at(0).yMax, 800.25);
    // flags 也要能读回来 —— AI 路径靠它拿 confidence / severity。
    QCOMPARE(shapes.at(0).flags.value(QStringLiteral("confidence")).toDouble(), 0.93);
    QCOMPARE(shapes.at(0).flags.value(QStringLiteral("source")).toString(),
             QStringLiteral("AI"));

    // 原生 labelme 顶层字段一个都不能少。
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

    // ⚠️ labelme 要求每个 shape 的 flags 是 str->bool。我们把 AI 元数据
    //    （confidence / source / …）放进扩展对象 weld，flags 只留布尔开关。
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

// -- 容错 -----------------------------------------------------------------

void ReviewDocumentTest::missingFieldsLoadWithWarnings() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // 只有 shapes 的最小文件 —— labelme 自己导出的就是这个样子。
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

    // 几何读到了。
    QCOMPARE(loaded.shapes.size(), 1);
    QCOMPARE(loaded.shapes.at(0).label, QStringLiteral("气孔"));
    QCOMPARE(loaded.shapes.at(0).xMin, 100.0);
    // 缺 id 时补一个 —— 整数域，不是 0。
    QVERIFY(loaded.shapes.at(0).id > 0);
    // 缺的评片字段取默认值，界面要有东西可显示。
    QCOMPARE(loaded.bitDepth, 16);
    QVERIFY(!loaded.spacing.calibrated);
    QCOMPARE(loaded.spacing.x, 1.0);

    // ⚠️ 但**必须给出告警**。静默填充的话，用户看到的是「导入成功」，
    //    而实际上像素间距是假的 1.0 —— 所有 mm 读数都会错得离谱。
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
    // 空对象是「能打开、但什么都没有」—— 算加载成功，但告警一堆。
    QVERIFY(readReviewDocument(path, &loaded));
    QVERIFY(loaded.shapes.isEmpty());
    QVERIFY(!loaded.warnings.isEmpty());
}

void ReviewDocumentTest::versionMismatchLoadsInCompatibilityMode() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // 未来版本（或手改过的）文件：能认的字段照读，认不出的忽略。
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
    // 几何与评片字段照常读出来。
    QCOMPARE(loaded.shapes.size(), future.shapes.size());
    QCOMPARE(loaded.form.standard, future.form.standard);
    QCOMPARE(loaded.view.rotation, future.view.rotation);
    // 但要说清楚「版本不一样」。
    QVERIFY2(loaded.warnings.join(QStringLiteral(" ")).contains(QStringLiteral("9.9")),
             "版本不符时没有告知用户");
}

void ReviewDocumentTest::illegalPixelSpacingFallsBack() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // 间距写成 0 或负数会让所有 mm 读数变成 0 / 负数 —— 那比「未标定」
    // 危险得多：未标定只是一句提示，负间距会静默算出错误长度。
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
    // 1) 正常
    shapes.append(QJsonObject{
        {QStringLiteral("label"), QStringLiteral("好框")},
        {QStringLiteral("points"), QJsonArray{QJsonArray{1.0, 2.0}, QJsonArray{3.0, 4.0}}},
        {QStringLiteral("shape_type"), QStringLiteral("rectangle")}});
    // 2) 只有一个点
    shapes.append(QJsonObject{
        {QStringLiteral("label"), QStringLiteral("缺点")},
        {QStringLiteral("points"), QJsonArray{QJsonArray{1.0, 2.0}}}});
    // 3) 点里塞了字符串
    shapes.append(QJsonObject{
        {QStringLiteral("label"), QStringLiteral("坏坐标")},
        {QStringLiteral("points"),
         QJsonArray{QJsonArray{QStringLiteral("x"), 2.0}, QJsonArray{3.0, 4.0}}}});
    // 4) 根本不是对象
    shapes.append(QStringLiteral("我不是对象"));
    // 5) 又一个正常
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
    QCOMPARE(loaded.shapes.size(), 2);  ///< 两条好框
    QCOMPARE(loaded.shapes.at(0).label, QStringLiteral("好框"));
    QCOMPARE(loaded.shapes.at(1).label, QStringLiteral("好框二"));

    // ⚠️ 跳过的条数要**说出来**。静默跳过时用户只看到「导入 2 条」，
    //    而文件里明明有 5 条 —— 他会以为是自己记错了。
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
    // 「JSON 损坏」而不说坏在哪，用户只能拿编辑器一行行找。
    QVERIFY2(loaded.warnings.join(QStringLiteral(" ")).contains(QStringLiteral("字节")),
             "JSON 解析失败的告警里没有位置信息");

    // 文件根本不存在时也要给出可读的原因，而不是静默失败。
    ReviewDocument missing;
    QVERIFY(!readReviewDocument(dir.filePath(QStringLiteral("nope.json")), &missing));
    QVERIFY(!missing.warnings.isEmpty());
}

// -- 写盘 -----------------------------------------------------------------

void ReviewDocumentTest::writeToBadDirectoryFailsWithoutFile() {
    const ReviewDocument document = makeFullDocument();
    // 造一个**跨平台**都不可写的目标：让父路径指向一个**文件**，
    // 于是 mkpath 必定失败。
    //   原先写死 /proc/...（Linux 上不可写），但 Windows 上它被解释成
    //   当前盘的 \proc\...，反而建得出来 —— 测试因此在 Windows 上假失败。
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

    // 空路径同样拒绝。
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

    // 不留 .part 残骸。
    for (const QString& name : QDir(dir.path()).entryList(QDir::Files)) {
        QVERIFY2(!name.endsWith(QStringLiteral(".part")),
                 qPrintable(QStringLiteral("留下了临时文件 %1").arg(name)));
    }
}

// -- 边界 -----------------------------------------------------------------

void ReviewDocumentTest::rotationIsNormalizedIntoRange() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // 旋转写进 7 的话像素会转到不存在的方向 —— 归一化到 [0,4)。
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
    QCOMPARE(loaded.view.rotation, 3);  ///< 7 % 4

    // 缩放写成 0 同样危险（除以 0），退回 1.0 并告警。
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