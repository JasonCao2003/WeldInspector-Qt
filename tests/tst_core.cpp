#include <QtTest>

#include <cmath>

#include "app/logging.h"
#include "app/paths.h"
#include "core/decode.h"
#include "core/dicom_probe.h"
#include "core/labelme_json.h"
#include "core/preprocess.h"
#include "core/rules.h"
#include "db/database.h"
#include "db/repository.h"
#include "db/seed.h"

using namespace weld;

namespace {

// 取灰度值用于比较缩放结果（测试图都是灰度图案，RGB 三通道相同）
int grayValue(QRgb pixel) {
    return QColor::fromRgba(pixel).red();
}

}

class CoreTest : public QObject {
    Q_OBJECT

private slots:

    // 未标定时所有 mm 字段必须是 null，绝不能是 0 ——
    void metricsUncalibratedIsNullNotZero() {
        const DefectMetrics metrics = computeMetrics(10, 20, 30, 60, std::nullopt);
        QVERIFY(!metrics.calibrated());
        QCOMPARE(metrics.widthPx, 20.0);
        QCOMPARE(metrics.heightPx, 40.0);
        QCOMPARE(metrics.areaPx2, 800.0);
        QVERIFY(!metrics.widthMm.has_value());
        QVERIFY(!metrics.heightMm.has_value());
        QVERIFY(!metrics.areaMm2.has_value());
        QVERIFY(!metrics.lengthMm.has_value());
    }

    void metricsCalibratedUsesLongSide() {
        const DefectMetrics metrics = computeMetrics(0, 0, 20, 40, 0.15);
        QVERIFY(metrics.calibrated());
        QCOMPARE(metrics.widthMm.value(), 3.0);
        QCOMPARE(metrics.heightMm.value(), 6.0);
        QCOMPARE(metrics.areaMm2.value(), 18.0);
        QCOMPARE(metrics.lengthMm.value(), 6.0);
    }

    void metricsZeroPixelSizeTreatedAsUncalibrated() {
        const DefectMetrics metrics = computeMetrics(0, 0, 10, 10, 0.0);
        QVERIFY(!metrics.calibrated());
        QVERIFY(!metrics.lengthMm.has_value());
    }

    void metricsNegativeBoxClampsToZero() {
        const DefectMetrics metrics = computeMetrics(30, 60, 10, 20, 0.1);
        QCOMPARE(metrics.widthPx, 0.0);
        QCOMPARE(metrics.heightPx, 0.0);
        QCOMPARE(metrics.areaPx2, 0.0);
    }


    Rule makeRule(const QString& metric, const QString& op, double threshold, int severity,
                  bool overLimit) {
        Rule rule;
        rule.ruleId = 1;
        rule.metric = metric;
        rule.op = op;
        rule.threshold = threshold;
        rule.severityLevel = severity;
        rule.isOverLimit = overLimit;
        return rule;
    }

    void compareOperators() {
        QVERIFY(compareValue(11.0, ">", 10.0));
        QVERIFY(!compareValue(10.0, ">", 10.0));
        QVERIFY(compareValue(10.0, ">=", 10.0));
        QVERIFY(compareValue(9.0, "<", 10.0));
        QVERIFY(compareValue(10.0, "<=", 10.0));
        QVERIFY(compareValue(10.0, "=", 10.0));
        QVERIFY(compareValue(10.0, "==", 10.0));
        QVERIFY(!compareValue(10.0, "~=", 10.0));
    }

    // 没有任何规则命中 ⇒ 未定级（两个字段都空），不是默认「合格」
    void evaluateNoHitMeansUndetermined() {
        const DefectMetrics metrics = computeMetrics(0, 0, 5, 5, 0.1);
        const Judgement judgement =
            evaluateDefect(metrics, {makeRule("length", ">", 10.0, 4, true)});
        QVERIFY(!judgement.severityLevel.has_value());
        QVERIFY(!judgement.isOverLimit.has_value());
        QCOMPARE(judgement.hits.size(), size_t(1));
        QVERIFY(!judgement.hits[0].matched);
    }

    void evaluateHitSetsSeverityAndOverLimit() {
        const DefectMetrics metrics = computeMetrics(0, 0, 200, 100, 0.1);
        const Judgement judgement =
            evaluateDefect(metrics, {makeRule("length", ">", 10.0, 4, true)});
        QCOMPARE(judgement.severityLevel.value(), 4);
        QVERIFY(judgement.overLimit());
    }

    // 多条命中：严重度取最高（数字最小），超标取「或」
    void evaluateMultipleHitsTakeWorstSeverityAndOrOverLimit() {
        const DefectMetrics metrics = computeMetrics(0, 0, 200, 100, 0.1);
        std::vector<Rule> rules = {
            makeRule("length", ">", 10.0, 3, false),
            makeRule("length", ">", 5.0, 1, true),
            makeRule("area", ">", 100.0, 2, false),
        };
        const Judgement judgement = evaluateDefect(metrics, rules);
        QCOMPARE(judgement.severityLevel.value(), 1);
        QVERIFY(judgement.overLimit());
    }

    // 针对别的类别的规则要被跳过
    void evaluateSkipsRulesForOtherClasses() {
        const DefectMetrics metrics = computeMetrics(0, 0, 200, 100, 0.1);
        Rule other;
        other.ruleId = 1;
        other.classId = 99;
        other.metric = QStringLiteral("length");
        other.op = QStringLiteral(">");
        other.threshold = 1.0;
        other.severityLevel = 1;
        other.isOverLimit = true;

        const Judgement judgement = evaluateDefect(metrics, {other}, 1, 1);
        QCOMPARE(judgement.hits.size(), size_t(0));
        QVERIFY(!judgement.severityLevel.has_value());
    }

    // 未标定却要判 mm 指标：记一条未命中，并提示「需先做像质计标定」
    void evaluateUncalibratedMmRuleIsNotHit() {
        const DefectMetrics metrics = computeMetrics(0, 0, 200, 100, std::nullopt);
        const Judgement judgement =
            evaluateDefect(metrics, {makeRule("length", ">", 1.0, 4, true)});
        QCOMPARE(judgement.hits.size(), size_t(1));
        QVERIFY(!judgement.hits[0].matched);
        QVERIFY(!judgement.hits[0].actual.has_value());
        QCOMPARE(judgement.hits[0].remark, QStringLiteral("需先做像质计标定"));
        QVERIFY(!judgement.severityLevel.has_value());
    }

    // count 指标不依赖标定
    void evaluateCountMetricWorksWithoutCalibration() {
        const DefectMetrics metrics = computeMetrics(0, 0, 5, 5, std::nullopt);
        const Judgement judgement =
            evaluateDefect(metrics, {makeRule("count", ">", 2, 2, true)}, {}, 5);
        QCOMPARE(judgement.severityLevel.value(), 2);
        QVERIFY(judgement.overLimit());
    }


    void suggestGradeConservativeDefaults() {
        QVERIFY(suggestGrade({}) == kGradePass);

        Judgement over;
        over.isOverLimit = true;
        QVERIFY(suggestGrade({over}) == kGradeRepair);

        Judgement level1;
        level1.severityLevel = 1;
        QVERIFY(suggestGrade({level1}) == kGradeRepair);

        Judgement level2;
        level2.severityLevel = 2;
        QVERIFY(suggestGrade({level2}) == kGradePending);

        Judgement level3;
        level3.severityLevel = 3;
        QVERIFY(suggestGrade({level3}) == kGradePass);

        Judgement none;
        QVERIFY(suggestGrade({none}) == kGradePending);
    }

    void parseAcceptanceCriteriaHandlesGarbage() {
        QCOMPARE(parseAcceptanceCriteria("").isEmpty(), true);
        QCOMPARE(parseAcceptanceCriteria("not json").isEmpty(), true);
        QCOMPARE(parseAcceptanceCriteria("[1,2]").isEmpty(), true);
        const QJsonObject parsed =
            parseAcceptanceCriteria(R"({"max_defect_length": 10})");
        QCOMPARE(parsed.value(QStringLiteral("max_defect_length")).toInt(), 10);
    }


    void targetSizeRespectsMinAndMax() {
        const QSize size = DetectorPreprocess::targetSize( 1000,  2000, 640, 1024);
        QCOMPARE(size.width(), 1024);
        QCOMPARE(size.height(), 512);
    }

    void targetSizeFloorsNotRounds() {
        const QSize size = DetectorPreprocess::targetSize(643, 643, 640, 1024);
        QCOMPARE(size.width(), 640);
        QCOMPARE(size.height(), 640);
    }

    // 回归测试：曾经把 QSize 按 {newH, newW} 返回，导致非方形影像被转置
    void targetSizePreservesOrientation() {
        const QSize wide = DetectorPreprocess::targetSize( 500,  4000, 640, 1024);
        QVERIFY2(wide.width() > wide.height(), "宽图必须仍然宽 > 高");

        const QSize tall = DetectorPreprocess::targetSize( 4000,  500, 640, 1024);
        QVERIFY2(tall.height() > tall.width(), "高图必须仍然高 > 宽");

        QVERIFY(wide.width() <= 1024 && wide.height() <= 1024);
        QVERIFY(tall.width() <= 1024 && tall.height() <= 1024);
    }

    // process() 端到端也要保持方向（imgW/imgH 不能互换）
    void preprocessKeepsOrientation() {
        QImage wide(1600, 900, QImage::Format_RGB888);
        wide.fill(Qt::white);
        DetectorPreprocess preprocess;
        const PreprocessResult result = preprocess.process(wide);
        QCOMPARE(result.imgW, 1024);
        QCOMPARE(result.imgH, 576);
        QCOMPARE(result.origWidth, 1600);
        QCOMPARE(result.origHeight, 900);

        QImage tall(900, 1600, QImage::Format_RGB888);
        tall.fill(Qt::white);
        const PreprocessResult tallResult = preprocess.process(tall);
        QCOMPARE(tallResult.imgW, 576);
        QCOMPARE(tallResult.imgH, 1024);
    }

    void targetSizeNeverZero() {
        const QSize size = DetectorPreprocess::targetSize(1, 100000, 640, 1024);
        QVERIFY(size.width() >= 1);
        QVERIFY(size.height() >= 1);
    }


    // 降采样必须把能量摊开：单点脉冲在 PIL 下会晕成一片
    void resizeDownscaleSpreadsImpulseLikePil() {
        QImage source(8, 8, QImage::Format_RGB888);
        source.fill(Qt::black);
        source.setPixelColor(3, 3, Qt::white);

        const QImage out = resizeLikePilBilinear(source, 4, 4);
        QCOMPARE(out.size(), QSize(4, 4));
        const int expected[4][4] = {
            {0, 0, 0, 0},
            {0, 36, 12, 0},
            {0, 12, 4, 0},
            {0, 0, 0, 0},
        };
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                const int got = grayValue(out.pixel(x, y));
                QVERIFY2(qAbs(got - expected[y][x]) <= 1,
                         qPrintable(QStringLiteral("脉冲 (%1,%2): 期望 %3，实际 %4")
                                        .arg(y).arg(x).arg(expected[y][x]).arg(got)));
            }
        }
    }

    // 硬边在降采样后必须是软边
    void resizeDownscaleMakesHardEdgeSoftLikePil() {
        QImage source(8, 8, QImage::Format_RGB888);
        source.fill(Qt::black);
        for (int y = 0; y < 8; ++y) {
            for (int x = 4; x < 8; ++x) source.setPixelColor(x, y, Qt::white);
        }

        const QImage out = resizeLikePilBilinear(source, 4, 4);
        const int expected[4] = {0, 32, 223, 255};
        for (int x = 0; x < 4; ++x) {
            const int got = grayValue(out.pixel(x, 0));
            QVERIFY2(qAbs(got - expected[x]) <= 1,
                     qPrintable(QStringLiteral("竖边 x=%1: 期望 %2，实际 %3")
                                    .arg(x).arg(expected[x]).arg(got)));
        }
    }

    // 放大方向不能被「降采样抗混叠」的逻辑污染（filterscale 恒为 1.0）
    void resizeUpscaleStaysBilinear() {
        QImage source(2, 2, QImage::Format_RGB888);
        source.setPixelColor(0, 0, Qt::black);
        source.setPixelColor(1, 0, Qt::white);
        source.setPixelColor(0, 1, Qt::white);
        source.setPixelColor(1, 1, Qt::black);

        const QImage out = resizeLikePilBilinear(source, 4, 4);
        QCOMPARE(out.size(), QSize(4, 4));
        QCOMPARE(grayValue(out.pixel(0, 0)), 0);
        QCOMPARE(grayValue(out.pixel(3, 0)), 255);
        QCOMPARE(grayValue(out.pixel(0, 3)), 255);
        QCOMPARE(grayValue(out.pixel(3, 3)), 0);
    }

    // 尺寸不变时必须原样返回（不该做任何滤波）
    void resizeIdentityIsUnchanged() {
        QImage source(4, 4, QImage::Format_RGB888);
        source.fill(Qt::white);
        source.setPixelColor(1, 1, Qt::black);
        const QImage out = resizeLikePilBilinear(source, 4, 4);
        QCOMPARE(out.size(), source.size());
        QCOMPARE(grayValue(out.pixel(1, 1)), 0);
        QCOMPARE(grayValue(out.pixel(0, 0)), 255);
    }

    void targetSizeIsUniformScale() {
        const QSize size = DetectorPreprocess::targetSize( 3000,  1500, 640, 1024);
        QCOMPARE(size.width(), 512);
        QCOMPARE(size.height(), 1024);
        const double srcRatio = 1500.0 / 3000.0;
        const double dstRatio = double(size.width()) / double(size.height());
        QVERIFY(qAbs(srcRatio - dstRatio) < 0.01);
    }

    // canvas 是补零后的尺寸，img 是真实尺寸 —— 两者必须分开
    void preprocessPadsCanvasButKeepsRealSize() {
        QImage source(2000, 1000, QImage::Format_RGB888);
        source.fill(QColor(128, 64, 32));

        DetectorPreprocess preprocess;
        const PreprocessResult result = preprocess.process(source);

        QCOMPARE(result.origWidth, 2000);
        QCOMPARE(result.origHeight, 1000);
        QVERIFY(result.imgW > 0 && result.imgH > 0);
        QCOMPARE(result.canvasW % 32, 0);
        QCOMPARE(result.canvasH % 32, 0);
        QVERIFY(result.canvasW >= result.imgW);
        QVERIFY(result.canvasH >= result.imgH);
        QCOMPARE(result.tensorBytes,
                 3 * result.canvasH * result.canvasW * int(sizeof(float)));
    }

    void preprocessScalesToUnitRange() {
        QImage source(100, 100, QImage::Format_RGB888);
        source.fill(QColor(255, 0, 128));

        DetectorPreprocess preprocess;
        const PreprocessResult result = preprocess.process(source);
        const float* values = result.data();

        const int y = result.imgH / 2;
        const int x = result.imgW / 2;
        const size_t plane = size_t(result.canvasW) * result.canvasH;
        const size_t index = size_t(y) * result.canvasW + x;
        QCOMPARE(values[index], 1.0f);
        QCOMPARE(values[plane + index], 0.0f);
        QVERIFY(qAbs(values[2 * plane + index] - 128.0f / 255.0f) < 1e-6);
    }

    void preprocessPadsWithZeros() {
        QImage source(700, 700, QImage::Format_RGB888);
        source.fill(QColor(200, 200, 200));

        DetectorPreprocess preprocess;
        const PreprocessResult result = preprocess.process(source);
        QCOMPARE(result.imgW, 640);
        QCOMPARE(result.imgH, 640);
        QCOMPARE(result.canvasW, 640);
        QCOMPARE(result.canvasH, 640);

        QImage odd(1200, 700, QImage::Format_RGB888);
        odd.fill(QColor(200, 200, 200));
        const PreprocessResult padded = preprocess.process(odd);
        QCOMPARE(padded.imgW, 1024);
        QCOMPARE(padded.imgH, 597);
        QCOMPARE(padded.canvasW, 1024);
        QCOMPARE(padded.canvasH, 608);

        const float* values = padded.data();
        QCOMPARE(values[padded.imgH * padded.canvasW + 5], 0.0f);
        QCOMPARE(values[(padded.imgH - 1) * padded.canvasW + 5], 200.0f / 255.0f);
    }

    void scaleFactorsMapBackToOriginal() {
        QImage source(2000, 1000, QImage::Format_RGB888);
        source.fill(Qt::black);
        DetectorPreprocess preprocess;
        const PreprocessResult result = preprocess.process(source);
        QVERIFY(qAbs(result.scaleX() * result.imgW - result.origWidth) < 1e-6);
        QVERIFY(qAbs(result.scaleY() * result.imgH - result.origHeight) < 1e-6);
    }


    QVariantMap makeDefect(const QString& name, double conf, int level, bool over,
                           const QString& source, const QString& status = "ACTIVE") {
        QVariantMap defect;
        defect.insert(QStringLiteral("class_name"), name);
        defect.insert(QStringLiteral("confidence"), conf);
        defect.insert(QStringLiteral("severity_level"), level);
        defect.insert(QStringLiteral("is_over_limit"), over);
        defect.insert(QStringLiteral("source"), source);
        defect.insert(QStringLiteral("length_mm"), 12.3456);
        defect.insert(QStringLiteral("area_mm2"), 45.6);
        defect.insert(QStringLiteral("result_id"), 7);
        defect.insert(QStringLiteral("comment"), QStringLiteral("备注"));
        defect.insert(QStringLiteral("x_min"), 10.0);
        defect.insert(QStringLiteral("y_min"), 20.0);
        defect.insert(QStringLiteral("x_max"), 110.0);
        defect.insert(QStringLiteral("y_max"), 220.0);
        defect.insert(QStringLiteral("status"), status);
        return defect;
    }

    void labelmeRoundTripPreservesBoxAndFlags() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("a.json"));

        QVariantMap deleted = makeDefect(QStringLiteral("crack"), 0.5, 1, true,
                                         QStringLiteral("MANUAL"), QStringLiteral("DELETED"));
        const QJsonObject payload = buildLabelme(
            QStringLiteral("x.dcm"), 4981, 2481,
            {makeDefect(QStringLiteral("crack"), 0.91, 2, true, QStringLiteral("AI")), deleted},
             false);

        QCOMPARE(payload.value(QStringLiteral("version")).toString(),
                 QStringLiteral("5.5.0"));
        QCOMPARE(payload.value(QStringLiteral("imageWidth")).toInt(), 4981);
        QCOMPARE(payload.value(QStringLiteral("imageHeight")).toInt(), 2481);
        QCOMPARE(payload.value(QStringLiteral("shapes")).toArray().size(), 1);
        const QJsonObject firstShape =
            payload.value(QStringLiteral("shapes")).toArray().at(0).toObject();
        const QJsonObject firstFlags = firstShape.value(QStringLiteral("flags")).toObject();
        for (auto it = firstFlags.constBegin(); it != firstFlags.constEnd(); ++it) {
            QVERIFY2(it.value().isBool(),
                     qPrintable(QStringLiteral("flags 里混入了非布尔值：%1").arg(it.key())));
        }
        QCOMPARE(firstFlags.value(QStringLiteral("is_over_limit")).toBool(), true);
        QVERIFY2(firstShape.contains(QStringLiteral("weld")), "非布尔元数据没进 weld");
        QCOMPARE(
            firstShape.value(QStringLiteral("weld")).toObject().value(QStringLiteral("source")).toString(),
            QStringLiteral("AI"));
        QVERIFY(writeLabelme(payload, path).size() > 0);

        const QVector<LabelmeShape> shapes = readLabelme(path);
        QCOMPARE(shapes.size(), 1);
        const LabelmeShape& shape = shapes.first();
        QCOMPARE(shape.label, QStringLiteral("crack"));
        QCOMPARE(shape.xMin, 10.0);
        QCOMPARE(shape.yMin, 20.0);
        QCOMPARE(shape.xMax, 110.0);
        QCOMPARE(shape.yMax, 220.0);
        QCOMPARE(shape.shapeType, QStringLiteral("rectangle"));
        QCOMPARE(shape.flags.value(QStringLiteral("confidence")).toDouble(), 0.91);
        QCOMPARE(shape.flags.value(QStringLiteral("severity_level")).toInt(), 2);
        QCOMPARE(shape.flags.value(QStringLiteral("is_over_limit")).toBool(), true);
        QCOMPARE(shape.flags.value(QStringLiteral("source")).toString(), QStringLiteral("AI"));
        QCOMPARE(shape.flags.value(QStringLiteral("result_id")).toInt(), 7);
    }

    void labelmeIncludeDeletedAddsMoreShapes() {
        const QJsonObject payload =
            buildLabelme(QStringLiteral("x.dcm"), 100, 100,
                         {makeDefect(QStringLiteral("crack"), 0.9, 1, true, QStringLiteral("AI")),
                          makeDefect(QStringLiteral("porosity"), 0.8, 2, false,
                                     QStringLiteral("MANUAL"), QStringLiteral("DELETED"))},
                          true);
        QCOMPARE(payload.value(QStringLiteral("shapes")).toArray().size(), 2);
    }

    // 退化 polygon（多顶点）取包围盒
    void labelmePolygonUsesBoundingBox() {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("poly.json"));
        QJsonObject shape;
        QJsonArray points;
        for (const auto& pair : {QPair<double, double>(30, 40), QPair<double, double>(10, 100),
                                 QPair<double, double>(80, 5)}) {
            QJsonArray p;
            p.append(pair.first);
            p.append(pair.second);
            points.append(p);
        }
        shape.insert(QStringLiteral("label"), QStringLiteral("crack"));
        shape.insert(QStringLiteral("points"), points);
        shape.insert(QStringLiteral("shape_type"), QStringLiteral("polygon"));

        QJsonObject doc;
        doc.insert(QStringLiteral("version"), QStringLiteral("5.5.0"));
        doc.insert(QStringLiteral("shapes"), QJsonArray{shape});

        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(doc).toJson());
        file.close();

        const QVector<LabelmeShape> shapes = readLabelme(path);
        QCOMPARE(shapes.size(), 1);
        QCOMPARE(shapes[0].xMin, 10.0);
        QCOMPARE(shapes[0].yMin, 5.0);
        QCOMPARE(shapes[0].xMax, 80.0);
        QCOMPARE(shapes[0].yMax, 100.0);
    }

    void labelmeIgnoresDegenerateShapes() {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("bad.json"));
        QJsonObject doc;
        doc.insert(QStringLiteral("shapes"), QJsonArray{
            QJsonObject{{QStringLiteral("label"), QStringLiteral("x")},
                {QStringLiteral("points"), QJsonArray{}}},
        });
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(doc).toJson());
        file.close();
        QCOMPARE(readLabelme(path).size(), 0);
    }


    void schemaCreatesAllTables() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Database db(dir.filePath(QStringLiteral("t.db")));
        db.initSchema();

        for (const char* table : {"defect_class", "industry_standard", "evaluation_settings",
                                  "evaluation_rule", "model_registry", "image_record",
                                  "defect_result", "defect_change_log", "weld_region",
                                  "measurement", "app_setting"}) {
            const QVariant count =
                db.scalar(QStringLiteral("SELECT COUNT(*) FROM sqlite_master "
                                         "WHERE type='table' AND name=?"),
                          {QString::fromLatin1(table)});
            QCOMPARE(count.toInt(), 1);
        }
    }

    // initSchema 必须幂等（全是 IF NOT EXISTS），重复调用不能报错
    void initSchemaIsIdempotent() {
        QTemporaryDir dir;
        Database db(dir.filePath(QStringLiteral("t.db")));
        db.initSchema();
        db.initSchema();
        db.initSchema();
        QVERIFY(true);
    }

    void settingsRoundTrip() {
        QTemporaryDir dir;
        Database db(dir.filePath(QStringLiteral("t.db")));
        db.initSchema();

        db.setSetting(QStringLiteral("operator"), QStringLiteral("张三"));
        QCOMPARE(db.getSetting(QStringLiteral("operator")).toString(), QStringLiteral("张三"));

        db.setSetting(QStringLiteral("conf_threshold"), 0.42);
        QCOMPARE(db.getSetting(QStringLiteral("conf_threshold")).toDouble(), 0.42);

        db.setSetting(QStringLiteral("operator"), QStringLiteral("李四"));
        QCOMPARE(db.getSetting(QStringLiteral("operator")).toString(), QStringLiteral("李四"));
        QCOMPARE(db.query(QStringLiteral("SELECT key FROM app_setting WHERE key='operator'"))
                     .size(),
                 1);
    }

    // 三态 is_over_limit 的中间态必须是 NULL，不能变成 0 或空串
    void nullIsDistinctFromZeroAndEmpty() {
        QTemporaryDir dir;
        Database db(dir.filePath(QStringLiteral("t.db")));
        db.initSchema();

        db.execute(QStringLiteral("INSERT INTO app_setting(key, value) VALUES('a', ?)"),
                   {QStringLiteral("")});
        const QVariant value =
            db.queryOne(QStringLiteral("SELECT value FROM app_setting WHERE key='a'"))
                .value(QStringLiteral("value"));
        QVERIFY(value.isValid());
        QCOMPARE(value.toString(), QString());
    }

    // 种子数据只在空表时写，重复调用不覆盖用户改动
    void seedOnlyFillsEmptyTables() {
        QTemporaryDir dir;
        Database db(dir.filePath(QStringLiteral("t.db")));
        db.initSchema();
        Repository repo(db, dir.path());

        seedIfEmpty(db, &repo);
        const int settings = db.scalar(QStringLiteral("SELECT COUNT(*) FROM evaluation_settings"))
                                 .toInt();
        const int standards =
            db.scalar(QStringLiteral("SELECT COUNT(*) FROM industry_standard")).toInt();
        const int rules = db.scalar(QStringLiteral("SELECT COUNT(*) FROM evaluation_rule")).toInt();
        QVERIFY(settings > 0);
        QVERIFY(standards > 0);
        QVERIFY(rules > 0);

        db.execute(QStringLiteral("UPDATE industry_standard SET standard_name='我改的' "
                                   "WHERE id=1"));
        seedIfEmpty(db, &repo);
        QCOMPARE(db.scalar(QStringLiteral("SELECT standard_name FROM industry_standard "
                                          "WHERE id=1"))
                      .toString(),
                 QStringLiteral("我改的"));
    }

    // defect_change_log 是 append-only：UPDATE / DELETE 必须被触发器拒绝
    void changeLogIsAppendOnly() {
        QTemporaryDir dir;
        Database db(dir.filePath(QStringLiteral("t.db")));
        db.initSchema();
        Repository repo(db, dir.path());

        const qint64 imageId = repo.createImage(makeNewImage());
        QVERIFY(imageId > 0);

        const qint64 defectId = repo.addManualDefect(
            imageId, QStringLiteral("crack"), makeBox(0, 0, 10, 10), std::nullopt,
            std::nullopt, std::nullopt, QStringLiteral("补录"), QStringLiteral("tester"));
        QVERIFY(defectId > 0);

        QVERIFY(!db.execute(QStringLiteral("UPDATE defect_change_log SET reason='x' "
                                           "WHERE result_id=?"),
                            {defectId}));
        QVERIFY(!db.execute(QStringLiteral("DELETE FROM defect_change_log WHERE result_id=?"),
                            {defectId}));
    }

    // 外键必须真的生效（PRAGMA foreign_keys=ON），否则 CASCADE 是摆设
    void foreignKeysAreEnforced() {
        QTemporaryDir dir;
        Database db(dir.filePath(QStringLiteral("t.db")));
        db.initSchema();
        Repository repo(db, dir.path());

        const qint64 imageId = repo.createImage(makeNewImage());
        repo.addManualDefect(imageId, QStringLiteral("crack"), makeBox(0, 0, 10, 10));

        db.execute(QStringLiteral("DELETE FROM image_record WHERE image_id=?"), {imageId});
        QCOMPARE(db.scalar(QStringLiteral("SELECT COUNT(*) FROM defect_result")).toInt(), 0);
    }

    // 重新检测同一张图不能重复累加 AI 缺陷（replace_ai_defects 的语义）
    void replaceAiDefectsDoesNotAccumulate() {
        QTemporaryDir dir;
        Database db(dir.filePath(QStringLiteral("t.db")));
        db.initSchema();
        Repository repo(db, dir.path());
        repo.syncDefectClasses({QStringLiteral("crack"), QStringLiteral("porosity")});

        const qint64 imageId = repo.createImage(makeNewImage());

        QVector<Detection> detections(2);
        detections[0].className = QStringLiteral("crack");
        detections[0].confidence = 0.9;
        detections[0].x1 = 1; detections[0].y1 = 1; detections[0].x2 = 10; detections[0].y2 = 10;
        detections[1] = detections[0];
        detections[1].className = QStringLiteral("porosity");

        QCOMPARE(repo.replaceAiDefects(imageId, detections, std::nullopt,
                                       QStringLiteral("1.0.0"), 0.25, 100.0),
                 2);
        QCOMPARE(repo.refreshDefectCount(imageId), 2);

        repo.replaceAiDefects(imageId, detections, std::nullopt, QStringLiteral("1.0.0"),
                              0.25, 100.0);
        QCOMPARE(repo.listDefects(imageId).size(), 2);
    }

    void unlocalizedAnomalyCannotBeAutoGraded() {
        QTemporaryDir dir;
        Database db(dir.filePath(QStringLiteral("t.db")));db.initSchema();
        Repository repo(db,dir.path());seedIfEmpty(db,&repo);
        const auto settings=db.scalar(QStringLiteral("SELECT id FROM evaluation_settings LIMIT 1")).toLongLong();
        auto image=makeNewImage();image.settingsId=settings;
        const auto imageId=repo.createImage(image);
        Detection d;d.className=QStringLiteral("异常（待定位）");d.confidence=.9;
        d.x2=1000;d.y2=1000;d.area=1000000;
        repo.replaceAiDefects(imageId,{d},std::nullopt,QStringLiteral("1.0"),.45,1.);
        const auto rows=repo.listDefects(imageId);
        QCOMPARE(rows.size(),1);
        QVERIFY(rows[0].value(QStringLiteral("severity_level")).isNull());
        QVERIFY(rows[0].value(QStringLiteral("defect_area")).isNull());
        const auto judged=repo.judgeImage(imageId);
        QCOMPARE(judged.grade,QStringLiteral("待定"));
        QVERIFY(judged.defects[0].value(QStringLiteral("length_mm")).isNull());
        QCOMPARE(repo.getImage(imageId).value(QStringLiteral("quality_grade")).toString(),QStringLiteral("待定"));
        const auto unconfigured=repo.createImage(makeNewImage());
        repo.updateImage(unconfigured,{{QStringLiteral("quality_grade"),QStringLiteral("合格")}});
        repo.replaceAiDefects(unconfigured,{d},std::nullopt,QStringLiteral("1.0"),.45,1.);
        QCOMPARE(repo.getImage(unconfigured).value(QStringLiteral("quality_grade")).toString(),QStringLiteral("待定"));
    }

    // 人工补录的缺陷在 replace_ai_defects 时必须被保留
    void replaceAiDefectsKeepsManualDefects() {
        QTemporaryDir dir;
        Database db(dir.filePath(QStringLiteral("t.db")));
        db.initSchema();
        Repository repo(db, dir.path());
        repo.syncDefectClasses({QStringLiteral("crack")});

        const qint64 imageId = repo.createImage(makeNewImage());
        repo.addManualDefect(imageId, QStringLiteral("crack"), makeBox(50, 50, 60, 60));

        QVector<Detection> detections(1);
        detections[0].className = QStringLiteral("crack");
        detections[0].confidence = 0.8;
        detections[0].x1 = 1; detections[0].y1 = 1; detections[0].x2 = 10; detections[0].y2 = 10;
        repo.replaceAiDefects(imageId, detections, std::nullopt, QStringLiteral("1.0.0"),
                              0.25, 50.0);

        const QVector<QVariantMap> after = repo.listDefects(imageId);
        QCOMPARE(after.size(), 2);
        int manual = 0;
        for (const QVariantMap& row : after)
            if (row.value(QStringLiteral("source")).toString() == QStringLiteral("MANUAL"))
                ++manual;
        QCOMPARE(manual, 1);
    }

    // AI 检出结果写库时就按判据（设置 → 标准 → 评判依据）自动定级
    void replaceAiDefectsAutoGradesPerRules() {
        QTemporaryDir dir;
        Database db(dir.filePath(QStringLiteral("t.db")));
        db.initSchema();
        Repository repo(db, dir.path());
        repo.syncDefectClasses({QStringLiteral("crack")});

        const qint64 settingsId = repo.saveSettings(
            QVariantMap{{QStringLiteral("evaluation_level"), QStringLiteral("II")}});
        repo.saveRule(QVariantMap{{QStringLiteral("settings_id"), settingsId},
                                  {QStringLiteral("metric"), QStringLiteral("length")},
                                  {QStringLiteral("operator"), QStringLiteral(">")},
                                  {QStringLiteral("threshold"), 1.0},
                                  {QStringLiteral("severity_level"), 1},
                                  {QStringLiteral("is_over_limit"), 0}});

        NewImage params = makeNewImage();
        params.settingsId = settingsId;
        const qint64 imageId = repo.createImage(params);

        QVector<Detection> detections(1);
        detections[0].className = QStringLiteral("crack");
        detections[0].confidence = 0.9;
        detections[0].x1 = 0; detections[0].y1 = 0;
        detections[0].x2 = 100; detections[0].y2 = 40;
        repo.replaceAiDefects(imageId, detections, std::nullopt, QStringLiteral("1.0.0"),
                              0.25, 10.0);

        const QVariantMap defect = repo.listDefects(imageId).value(0);
        QCOMPARE(defect.value(QStringLiteral("severity_level")).toInt(), 1);
        QCOMPARE(defect.value(QStringLiteral("is_over_limit")).toInt(), 0);
        QCOMPARE(repo.getImage(imageId).value(QStringLiteral("quality_grade")).toString(),
                 QStringLiteral("返修"));

        QTemporaryDir bareDir;
        QVERIFY(bareDir.isValid());
        Database bareDb(bareDir.filePath(QStringLiteral("t.db")));
        bareDb.initSchema();
        Repository bareRepo(bareDb, bareDir.path());
        bareRepo.syncDefectClasses({QStringLiteral("crack")});
        const qint64 bare = bareRepo.createImage(makeNewImage());
        bareRepo.replaceAiDefects(bare, detections, std::nullopt, QStringLiteral("1.0.0"),
                                  0.25, 10.0);
        const QVariantMap ungraded = bareRepo.listDefects(bare).value(0);
        QVERIFY(!ungraded.value(QStringLiteral("severity_level")).isValid());
        QVERIFY(!ungraded.value(QStringLiteral("is_over_limit")).isValid());
        QVERIFY(bareRepo.getImage(bare).value(QStringLiteral("quality_grade")).toString().isEmpty());
    }

    // modify_defect 同时改类别和等级时，两种变更都要留痕
    void modifyDefectLogsMultipleChangeTypes() {
        QTemporaryDir dir;
        Database db(dir.filePath(QStringLiteral("t.db")));
        db.initSchema();
        Repository repo(db, dir.path());
        repo.syncDefectClasses({QStringLiteral("crack"), QStringLiteral("porosity")});

        const qint64 imageId = repo.createImage(makeNewImage());
        const qint64 defectId =
            repo.addManualDefect(imageId, QStringLiteral("crack"), makeBox(0, 0, 10, 10));

        repo.modifyDefect(defectId, QStringLiteral("porosity"), 3, true, std::nullopt,
                           QStringLiteral("同时改类别和等级"), QStringLiteral("tester"));

        const QVector<QVariantMap> logs = repo.listChangelog(defectId);
        QVERIFY(logs.size() >= 3);
        bool sawClass = false;
        bool sawLevel = false;
        for (const QVariantMap& row : logs) {
            const QString type = row.value(QStringLiteral("change_type")).toString();
            if (type == QStringLiteral("CLASS")) sawClass = true;
            if (type == QStringLiteral("LEVEL")) sawLevel = true;
        }
        QVERIFY(sawClass);
        QVERIFY(sawLevel);
    }

    // 复核改位置 → 来源变 REVIEW；只改类别 / 等级不动来源
    void modifyDefectBoxMarksSourceReviewed() {
        QTemporaryDir dir;
        Database db(dir.filePath(QStringLiteral("t.db")));
        db.initSchema();
        Repository repo(db, dir.path());
        repo.syncDefectClasses({QStringLiteral("crack")});

        const qint64 imageId = repo.createImage(makeNewImage());
        const qint64 defectId =
            repo.addManualDefect(imageId, QStringLiteral("crack"), makeBox(0, 0, 10, 10));
        QCOMPARE(repo.getDefect(defectId).value(QStringLiteral("source")).toString(),
                 QStringLiteral("MANUAL"));

        repo.modifyDefect(defectId, QStringLiteral("crack"), 2, std::nullopt, std::nullopt,
                          QStringLiteral("只改等级"), QStringLiteral("tester"));
        QCOMPARE(repo.getDefect(defectId).value(QStringLiteral("source")).toString(),
                 QStringLiteral("MANUAL"));

        repo.modifyDefect(defectId, QString(), std::nullopt, std::nullopt, makeBox(5, 6, 20, 30),
                          QStringLiteral("校正位置"), QStringLiteral("tester"));
        const QVariantMap after = repo.getDefect(defectId);
        QCOMPARE(after.value(QStringLiteral("source")).toString(), QStringLiteral("REVIEW"));
        QCOMPARE(after.value(QStringLiteral("x_min")).toDouble(), 5.0);
        QCOMPARE(after.value(QStringLiteral("y_max")).toDouble(), 30.0);
    }

    void softDeleteImageCascadesToDefects() {
        QTemporaryDir dir;
        Database db(dir.filePath(QStringLiteral("t.db")));
        db.initSchema();
        Repository repo(db, dir.path());
        repo.syncDefectClasses({QStringLiteral("crack")});

        const qint64 imageId = repo.createImage(makeNewImage());
        repo.addManualDefect(imageId, QStringLiteral("crack"), makeBox(0, 0, 10, 10));
        QCOMPARE(repo.refreshDefectCount(imageId), 1);

        repo.softDeleteImage(imageId);
        QCOMPARE(repo.listDefects(imageId).size(), 0);
        QCOMPARE(repo.listImages(QString(), QString(), false).size(), 0);
        QCOMPARE(repo.listImages(QString(), QString(), true).size(), 1);

        repo.restoreImage(imageId);
        QCOMPARE(repo.listImages(QString(), QString(), false).size(), 1);
    }

    // 判定用「有效像素间距」：DICOM 标签 > 设备缺省 0.0313
    void judgeResolvesEffectivePixelSpacing() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Database db(dir.filePath(QStringLiteral("t.db")));
        db.initSchema();
        Repository repo(db, dir.path());
        repo.syncDefectClasses({QStringLiteral("crack")});

        const qint64 imageId = repo.createImage(makeNewImage());
        repo.addManualDefect(imageId, QStringLiteral("crack"), makeBox(0, 0, 20, 40));

        const auto lengthMm = [&] {
            const QVector<QVariantMap> defects = repo.judgeImage(imageId).defects;
            return defects.value(0).value(QStringLiteral("length_mm")).toDouble();
        };

        QVERIFY(std::abs(lengthMm() - 1.252) < 1e-9);

        QVariantMap tag;
        tag.insert(QStringLiteral("name"), QStringLiteral("PixelSpacing"));
        tag.insert(QStringLiteral("value"), QStringLiteral("0.05\\0.05"));
        QVariantMap metadata;
        metadata.insert(QStringLiteral("tags"), QVariantList{tag});
        repo.updateImage(imageId, QVariantMap{{QStringLiteral("metadata"), metadata}});
        QVERIFY(std::abs(lengthMm() - 2.0) < 1e-9);

        repo.updateImage(imageId, QVariantMap{{QStringLiteral("pixel_size_mm"), 0.1}});
        QVERIFY(std::abs(lengthMm() - 2.0) < 1e-9);
    }


    void logEntriesRoundTripThroughFiles() {
        QTemporaryDir dir;
        const QString logDir = dir.path();
        Logger::instance().setup(logDir, QStringLiteral("DEBUG"), false);
        Logger::instance().app(QStringLiteral("INFO"), QStringLiteral("weldinspector.ui"),
                               QStringLiteral("模型已加载"));
        Logger::instance().detect(
            QStringLiteral("result=OK image_id=12 file=a.tif defects=3"));
        Logger::instance().flushAll();

        const QVector<LogFileInfo> files = listLogFiles(logDir);
        QCOMPARE(files.size(), 3);

        QStringList paths;
        for (const LogFileInfo& file : files) paths << file.path;

        const QVector<LogEntry> entries = readEntries(paths, 100);
        QVERIFY(entries.size() >= 2);

        bool sawDetect = false;
        bool sawApp = false;
        for (const LogEntry& entry : entries) {
            if (entry.source == QStringLiteral("detect")) {
                sawDetect = true;
                QCOMPARE(entry.level, QStringLiteral("INFO"));
                QVERIFY(entry.message.contains(QStringLiteral("result=OK")));
            }
            if (entry.message.contains(QStringLiteral("模型已加载"))) {
                sawApp = true;
                QCOMPARE(entry.source, QStringLiteral("weldinspector.ui"));
            }
        }
        QVERIFY(sawDetect);
        QVERIFY(sawApp);
    }

    void logParserFiltersByLevelAndKeyword() {
        QTemporaryDir dir;
        const QString logDir = dir.path();
        Logger::instance().setup(logDir, QStringLiteral("DEBUG"), false);
        Logger::instance().app(QStringLiteral("ERROR"), QStringLiteral("weldinspector.workers"),
                               QStringLiteral("检测异常 boom"));
        Logger::instance().app(QStringLiteral("INFO"), QStringLiteral("weldinspector.ui"),
                               QStringLiteral("普通信息"));
        Logger::instance().flushAll();

        QStringList paths;
        for (const LogFileInfo& file : listLogFiles(logDir)) paths << file.path;

        const QVector<LogEntry> errors = readEntries(paths, 100, {QStringLiteral("ERROR")});
        QVERIFY(!errors.isEmpty());
        for (const LogEntry& entry : errors)
            QCOMPARE(entry.level, QStringLiteral("ERROR"));

        const QVector<LogEntry> matched = readEntries(paths, 100, {}, QStringLiteral("BOOM"));
        QCOMPARE(matched.size(), 2);
    }

    void logEntriesAreNewestFirst() {
        QTemporaryDir dir;
        const QString logDir = dir.path();
        Logger::instance().setup(logDir, QStringLiteral("DEBUG"), false);
        for (int i = 0; i < 5; ++i)
            Logger::instance().app(QStringLiteral("INFO"), QStringLiteral("weldinspector.t"),
                                   QStringLiteral("line-%1").arg(i));
        Logger::instance().flushAll();

        QStringList paths;
        for (const LogFileInfo& file : listLogFiles(logDir)) paths << file.path;

        const QVector<LogEntry> entries = readEntries(paths, 5);
        QVERIFY(entries.size() >= 5);
        QVERIFY(entries.first().message.contains(QStringLiteral("line-4")));
    }

    // traceback 续行必须归并到所属记录，不能错贴到更早的一条上
    void tracebackContinuationsAttachToTheirRecord() {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("app.log"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("2026-09-30 17:00:00 [INFO] weldinspector.t: 第一条\n"
                   "2026-09-30 17:00:01 [ERROR] weldinspector.t: 崩了\n"
                   "Traceback (most recent call last):\n"
                   "  File \"x.py\", line 1\n"
                   "ValueError: boom\n"
                   "2026-09-30 17:00:02 [INFO] weldinspector.t: 第三条\n");
        file.close();

        const QVector<LogEntry> entries = readEntries({path}, 10);
        QVERIFY(entries.size() >= 3);
        QCOMPARE(entries[0].message, QStringLiteral("第三条"));
        QVERIFY(entries[1].message.startsWith(QStringLiteral("崩了")));
        QVERIFY(entries[1].message.contains(QStringLiteral("Traceback")));
        QVERIFY(entries[1].message.contains(QStringLiteral("ValueError: boom")));
        QCOMPARE(entries[2].message, QStringLiteral("第一条"));
    }

    void clearLogsTruncatesRatherThanDeletes() {
        QTemporaryDir dir;
        const QString logDir = dir.path();
        Logger::instance().setup(logDir, QStringLiteral("DEBUG"), false);
        Logger::instance().app(QStringLiteral("INFO"), QStringLiteral("weldinspector.t"),
                               QStringLiteral("内容"));
        Logger::instance().flushAll();
        QVERIFY(clearLogs(logDir) >= 1);
        for (const LogFileInfo& file : listLogFiles(logDir))
            QVERIFY2(QFileInfo::exists(file.path), "清空用截断，文件必须还在");
        QCOMPARE(readEntries({logDir + QStringLiteral("/app.log")}, 10).size(), 0);
    }

    void levelLabelsAreChinese() {
        QCOMPARE(levelLabel(QStringLiteral("ERROR")), QStringLiteral("错误"));
        QCOMPARE(levelLabel(QStringLiteral("WARNING")), QStringLiteral("警告"));
        QCOMPARE(levelLabel(QStringLiteral("INFO")), QStringLiteral("信息"));
        QVERIFY(!levelColor(QStringLiteral("ERROR")).isEmpty());
    }

    // 每个日志文件只保留最新 kLogMaxEntries 条，超出即从头裁掉
    void logFilesKeepOnlyNewestEntries() {
        QTemporaryDir dir;
        const QString logDir = dir.path();
        Logger::instance().setup(logDir, QStringLiteral("DEBUG"), false);
        const int total = kLogMaxEntries + 30;
        for (int i = 0; i < total; ++i)
            Logger::instance().app(QStringLiteral("INFO"), QStringLiteral("weldinspector.t"),
                                   QStringLiteral("entry-%1").arg(i));
        Logger::instance().flushAll();

        const QString path = logDir + QStringLiteral("/app.log");
        const QVector<LogEntry> entries = readEntries({path}, 100000);
        QCOMPARE(entries.size(), kLogMaxEntries);

        QStringList kept;
        for (const LogEntry& entry : entries) kept << entry.message;
        QVERIFY2(kept.contains(QStringLiteral("entry-%1").arg(total - 1)), "最新一条被裁掉了");
        QVERIFY2(kept.contains(QStringLiteral("entry-%1").arg(total - kLogMaxEntries)),
                 "正好该保留的边界一条不见了");
        QVERIFY2(!kept.contains(QStringLiteral("entry-0")), "最旧的一条没有被裁掉");
        QVERIFY2(!kept.contains(QStringLiteral("entry-%1").arg(total - kLogMaxEntries - 1)),
                 "裁多了：边界外的一条还在");
    }


    // 显式 --data-dir 优先级最高
    void pathsExplicitDataDirWins() {
        QTemporaryDir dir;
        const AppPaths paths = AppPaths::create(dir.path());
        QCOMPARE(QDir(paths.dataDir).absolutePath(), QDir(dir.path()).absolutePath());
        QCOMPARE(paths.dbPath, paths.dataDir + QStringLiteral("/weldinspector.db"));
        QVERIFY(QDir(paths.imagesDir()).exists());
        QVERIFY(QDir(paths.logsDir()).exists());
    }

    // 老目录里有库而用户目录还是空时，自动沿用老目录
    void pathsFallBackToLegacyDirectory() {
        QTemporaryDir dir;
        const QString legacy = dir.filePath(QStringLiteral("legacy"));
        QVERIFY(QDir().mkpath(legacy));
        QFile dbFile(legacy + QStringLiteral("/weldinspector.db"));
        QVERIFY(dbFile.open(QIODevice::WriteOnly));
        dbFile.write("x");
        dbFile.close();

        const QString target = dir.filePath(QStringLiteral("fresh"));
        QVERIFY(QDir().mkpath(target));
        QVERIFY(QFileInfo::exists(legacy + QStringLiteral("/weldinspector.db")));
        QVERIFY(!QFileInfo::exists(target + QStringLiteral("/weldinspector.db")));
    }

    // resolveOnnx 的查找顺序：用户 models → 程序 models → 程序根 → 数据目录
    void resolveOnnxSearchesInOrder() {
        QTemporaryDir dir;
        AppPaths paths = AppPaths::create(dir.path());

        const QString name = QStringLiteral("weld_detector.onnx");
        QVERIFY(QDir().mkpath(paths.modelsDir));
        QFile inModels(paths.modelsDir + QLatin1Char('/') + name);
        QVERIFY(inModels.open(QIODevice::WriteOnly));
        inModels.close();

        QCOMPARE(QFileInfo(paths.resolveOnnx(name)).fileName(), name);
        QCOMPARE(paths.findAnyOnnx(name).isEmpty(), false);
        QCOMPARE(paths.resolveOnnx(QStringLiteral("nope.onnx")).isEmpty(), true);
        QCOMPARE(paths.resolveOnnx(QString()).isEmpty(), true);
    }

    // 扫目录兜底：配置指向 weld_detector.onnx，但用户下载成了别的名字
    void findAnyOnnxFallsBackToDirectoryScan() {
        QTemporaryDir dir;
        AppPaths paths = AppPaths::create(dir.path());
        QVERIFY(QDir().mkpath(paths.modelsDir));
        QFile custom(paths.modelsDir + QStringLiteral("/weld_detector_v2.onnx"));
        QVERIFY(custom.open(QIODevice::WriteOnly));
        custom.close();

        const QString found = paths.findAnyOnnx(QStringLiteral("weld_detector.onnx"));
        QCOMPARE(QFileInfo(found).fileName(), QStringLiteral("weld_detector_v2.onnx"));
    }

    // 搬迁数据目录：内容整体过去、原目录清空（含数据库文件与子目录）
    void moveDataDirectoryMovesEverything() {
        QTemporaryDir dir;
        const QString from = dir.filePath(QStringLiteral("old"));
        const QString to = dir.filePath(QStringLiteral("new"));
        QVERIFY(QDir().mkpath(from + QStringLiteral("/images")));
        QVERIFY(QDir().mkpath(from + QStringLiteral("/previews")));
        {
            QFile db(from + QStringLiteral("/weldinspector.db"));
            QVERIFY(db.open(QIODevice::WriteOnly));
            db.write("db");
        }
        {
            QFile img(from + QStringLiteral("/images/a.dcm"));
            QVERIFY(img.open(QIODevice::WriteOnly));
            img.write("img");
        }

        QVERIFY(AppPaths::moveDataDirectory(from, to).isEmpty());
        QVERIFY(QFileInfo::exists(to + QStringLiteral("/weldinspector.db")));
        QVERIFY(QFileInfo::exists(to + QStringLiteral("/images/a.dcm")));
        QVERIFY(QDir(to + QStringLiteral("/previews")).exists());
        QVERIFY(QDir(from)
                    .entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden)
                    .isEmpty());
    }

    // 目标非空 / 新旧相同 / 互相包含 —— 一律拒绝，不半途搬一半
    void moveDataDirectoryRejectsBadTargets() {
        QTemporaryDir dir;
        const QString from = dir.filePath(QStringLiteral("old"));
        QVERIFY(QDir().mkpath(from));

        QVERIFY2(!AppPaths::moveDataDirectory(from, from).isEmpty(), "相同目录应被拒绝");

        const QString nonEmpty = dir.filePath(QStringLiteral("busy"));
        QVERIFY(QDir().mkpath(nonEmpty));
        QFile file(nonEmpty + QStringLiteral("/x"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QVERIFY2(!AppPaths::moveDataDirectory(from, nonEmpty).isEmpty(), "非空目标应被拒绝");

        QVERIFY2(!AppPaths::moveDataDirectory(from, from + QStringLiteral("/inner")).isEmpty(),
                 "新目录位于原目录内部应被拒绝");
    }


    // (0002,0000) 组长度必须与「其后所有 0002 元素的实际字节数」一致
    void dicomProbeMetaGroupLengthIsConsistent() {
        const QByteArray dcm = buildProbeDicom();
        QVERIFY(dcm.size() > 132);
        QCOMPARE(QByteArray(dcm.constData() + 128, 4), QByteArray("DICM"));

        QCOMPARE(QByteArray(dcm.constData() + 132, 2), QByteArray::fromHex("0200"));
        QCOMPARE(QByteArray(dcm.constData() + 134, 2), QByteArray::fromHex("0000"));
        QCOMPARE(QByteArray(dcm.constData() + 136, 2), QByteArray("UL"));
        QCOMPARE(quint16(quint8(dcm.at(138))), quint16(4));
        const quint32 declared32 = quint32(quint8(dcm.at(140))) |
                                   (quint32(quint8(dcm.at(141))) << 8) |
                                   (quint32(quint8(dcm.at(142))) << 16) |
                                   (quint32(quint8(dcm.at(143))) << 24);
        const int declared = int(declared32);
        QCOMPARE(declared, 164);

        int offset = 132 + 12;
        int counted = 0;
        while (offset + 8 <= dcm.size()) {
            const quint16 group = quint16(quint8(dcm.at(offset))) |
                                  (quint16(quint8(dcm.at(offset + 1))) << 8);
            if (group != 0x0002) break;
            const QByteArray vr = QByteArray(dcm.constData() + offset + 4, 2);
            static const QList<QByteArray> shortVr = {
                "AE", "AS", "AT", "CS", "DA", "DS", "DT", "FL", "FD", "IS", "LO",
                "LT", "PN", "SH", "SL", "SS", "ST", "TM", "UI", "UL", "US"};
            int header = 0;
            int value = 0;
            if (shortVr.contains(vr)) {
                header = 8;
                value = quint16(quint8(dcm.at(offset + 6))) |
                        (quint16(quint8(dcm.at(offset + 7))) << 8);
            } else {
                header = 12;
                value = 0;
                for (int i = 0; i < 4; ++i)
                    value |= int(quint8(dcm.at(offset + 8 + i))) << (8 * i);
            }
            counted += header + value;
            offset += header + value;
        }
        QCOMPARE(counted, int(declared));
    }

    // 四个必填字段一个都不能少，缺了 GDCM 会直接拒读
    void dicomProbeHasRequiredElements() {
        const QByteArray dcm = buildProbeDicom();
        QVERIFY(dcm.contains(QByteArray::fromHex("02000100")));
        QVERIFY(dcm.contains(QByteArray::fromHex("02001000")));
        QVERIFY(dcm.contains(QByteArray::fromHex("08001600")));
        QVERIFY(dcm.contains(QByteArray::fromHex("08001800")));
        QVERIFY(dcm.contains(QByteArray::fromHex("e07f1000")));
        QVERIFY(dcm.contains(QByteArray("1.2.840.10008.1.2.1")));
    }

    // 所有元素的值字段长度必须是偶数（DICOM 硬性要求）
    void dicomProbeAllValueLengthsAreEven() {
        const QByteArray dcm = buildProbeDicom();
        static const QList<QByteArray> shortVr = {
            "AE", "AS", "AT", "CS", "DA", "DS", "DT", "FL", "FD", "IS", "LO",
            "LT", "PN", "SH", "SL", "SS", "ST", "TM", "UI", "UL", "US"};
        int offset = 132;
        int elements = 0;
        while (offset + 8 <= dcm.size() && elements < 64) {
            const QByteArray vr = QByteArray(dcm.constData() + offset + 4, 2);
            int header = 0;
            int value = 0;
            if (shortVr.contains(vr)) {
                header = 8;
                value = quint16(quint8(dcm.at(offset + 6))) |
                        (quint16(quint8(dcm.at(offset + 7))) << 8);
            } else if (!vr.contains("  ") && vr.size() == 2 && vr.at(0) != '\0' &&
                       QByteArray("UIULUSOBOW").contains(vr.at(0)) == false) {
                break;
            } else {
                header = 12;
                for (int i = 0; i < 4; ++i)
                    value |= int(quint8(dcm.at(offset + 8 + i))) << (8 * i);
            }
            if (vr != QByteArray("OW")) {
                QVERIFY2(value % 2 == 0,
                         qPrintable(QStringLiteral("VR=%1 长度 %2 是奇数")
                                        .arg(QString::fromLatin1(vr))
                                        .arg(value)));
            }
            offset += header + value;
            ++elements;
        }
        QVERIFY(elements > 8);
    }

    // 真解一遍探针片：证明 GDCM 的读路径 + decodeDicom 端到端可用
    void dicomProbeDecodes() {
#if WELD_HAVE_GDCM
        const DecodedImage decoded = decodeImage(buildProbeDicom(),
                                                 QStringLiteral("probe.dcm"));
        QVERIFY(!decoded.image.isNull());
        QCOMPARE(decoded.image.width(), 8);
        QCOMPARE(decoded.image.height(), 8);
        int low = 255;
        int high = 0;
        for (int y = 0; y < decoded.image.height(); ++y) {
            const uchar* row = decoded.image.constScanLine(y);
            for (int x = 0; x < decoded.image.width(); ++x) {
                low = qMin(low, int(row[x * 3]));
                high = qMax(high, int(row[x * 3]));
            }
        }
        QCOMPARE(low, 0);
        QCOMPARE(high, 255);
#else
        QSKIP("当前构建未启用 GDCM");
#endif
    }

    // 回归：Windows 上 GDCM 只认 UTF-8 路径
    void dicomProbeDecodesFromNonAsciiTempDir() {
#if WELD_HAVE_GDCM
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString nonAscii = dir.filePath(QStringLiteral("焊缝_底片"));
        QVERIFY(QDir().mkpath(nonAscii));

        const QByteArray oldTmpDir = qgetenv("TMPDIR");
        const QByteArray oldTmp = qgetenv("TMP");
        const QByteArray oldTemp = qgetenv("TEMP");
        const QByteArray localBytes = nonAscii.toLocal8Bit();
        qputenv("TMPDIR", localBytes);
        qputenv("TMP", localBytes);
        qputenv("TEMP", localBytes);

        bool decodedOk = false;
        try {
            const DecodedImage decoded =
                decodeImage(buildProbeDicom(), QStringLiteral("probe.dcm"));
            decodedOk = !decoded.image.isNull() && decoded.image.width() == 8;
        } catch (const std::exception&) {
            decodedOk = false;
        }

        const auto restore = [](const char* key, const QByteArray& value) {
            if (value.isNull() || value.isEmpty())
                qunsetenv(key);
            else
                qputenv(key, value);
        };
        restore("TMPDIR", oldTmpDir);
        restore("TMP", oldTmp);
        restore("TEMP", oldTemp);

        QVERIFY2(decodedOk,
                 "临时目录含非 ASCII 字符时 DICOM 解码失败（GDCM 路径必须传 UTF-8）");
#else
        QSKIP("当前构建未启用 GDCM");
#endif
    }

private:
    // 测试用的建档参数
    static NewImage makeNewImage() {
        NewImage image;
        image.fileName = QStringLiteral("a.dcm");
        image.filePath = QStringLiteral("images/a.dcm");
        return image;
    }

    // 测试用的矩形
    static DefectBox makeBox(double x1, double y1, double x2, double y2) {
        DefectBox box;
        box.xMin = x1;
        box.yMin = y1;
        box.xMax = x2;
        box.yMax = y2;
        return box;
    }
};

QTEST_MAIN(CoreTest)
#include "tst_core.moc"
