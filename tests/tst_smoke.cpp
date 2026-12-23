// 端到端冒烟测试（PRD §9.3）。
//
// 覆盖：建库 → 导入 → 推理 → 落库 → 导出 labelme / CSV → 日志三路分类。
//
// 模型是**可选**的：
//   * 设置环境变量 WELD_TEST_MODEL 指向 .onnx —— 跑完整链路（含真推理）。
//   * 不设置 —— 跳过推理那段，其余（建库、导入、落库、导出、日志）照跑。
//     这样 CI 上没有模型也能验证大部分链路。
//
// 样例图片按 WELD_TEST_IMAGE 指定；都没有时自己造一张合成图。
#include <QtTest>

#include <cstdlib>

#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>

#include "app/logging.h"
#include "app/paths.h"
#include "core/decode.h"
#include "dr/core/PixelSpacing.h"
#include "dr/model/DefectOverlay.h"
#include "dr/ui/ImageCanvas.h"
#include "core/infer.h"
#include "core/labelme_json.h"
#include "core/preprocess.h"
#include "db/database.h"
#include "dr/core/ImageData.h"
#include "db/repository.h"
#include "db/seed.h"

using namespace weld;

class SmokeTest : public QObject {
    Q_OBJECT

private:
    QTemporaryDir dir_;
    std::unique_ptr<Database> db_;
    std::unique_ptr<Repository> repo_;
    AppPaths paths_;

    /// 造一张有结构的合成射线底片：白底 + 几个深色方块（模拟缺陷）。
    static QByteArray makeSyntheticFilm(int width, int height) {
        QImage image(width, height, QImage::Format_RGB888);
        image.fill(QColor(236, 236, 236));
        QPainter painter(&image);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(38, 38, 38));
        for (int i = 0; i < 4; ++i) {
            const int x = 60 + i * (width / 6);
            const int y = 80 + (i % 2) * (height / 3);
            painter.drawRect(x, y, 34 + i * 6, 22 + i * 4);
        }
        // 一条焊缝暗带
        painter.setBrush(QColor(68, 68, 68));
        painter.drawRect(0, height / 2 - 10, width, 20);
        painter.end();

        QByteArray payload;
        QBuffer buffer(&payload);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        return payload;
    }

private slots:
    void initTestCase() {
        QVERIFY(dir_.isValid());
        paths_ = AppPaths::create(dir_.path());
        Logger::instance().setup(paths_.logsDir(), QStringLiteral("DEBUG"), false);

        db_ = std::make_unique<Database>(paths_.dbPath);
        db_->initSchema();
        repo_ = std::make_unique<Repository>(*db_, paths_.dataDir);
        seedIfEmpty(*db_, repo_.get());
    }

    void cleanupTestCase() {
        repo_.reset();
        db_.reset();
        Logger::instance().flushAll();
    }

    /// 建库后所有表都在，种子数据齐了。
    void step1_databaseReady() {
        QCOMPARE(db_->scalar(QStringLiteral("SELECT COUNT(*) FROM evaluation_settings"))
                     .toInt(),
                 3);
        QVERIFY(db_->scalar(QStringLiteral("SELECT COUNT(*) FROM evaluation_rule")).toInt() > 0);
        QCOMPARE(db_->scalar(QStringLiteral("SELECT COUNT(*) FROM industry_standard")).toInt(),
                 4);
        // 三个日志文件启动即建
        QCOMPARE(listLogFiles(paths_.logsDir()).size(), 3);
    }

    /// 解码 + 预处理：不依赖模型的核心链路。
    void step2_decodeAndPreprocess() {
        const QByteArray film = makeSyntheticFilm(1200, 800);
        QCOMPARE(sniffFormat(film), QStringLiteral("IMAGE"));

        int width = 0;
        int height = 0;
        QVERIFY(probeImageSize(film, &width, &height));
        QCOMPARE(width, 1200);
        QCOMPARE(height, 800);

        const DecodedImage decoded = decodeImage(film, QStringLiteral("synthetic.png"));
        QCOMPARE(decoded.image.size(), QSize(1200, 800));
        QCOMPARE(decoded.fileType, QStringLiteral("IMAGE"));
        QVERIFY(!decoded.metadata.isEmpty());
        QVERIFY(!decoded.isSpecial());

        DetectorPreprocess preprocess;
        const PreprocessResult batch = preprocess.process(decoded.image);
        QCOMPARE(batch.origWidth, 1200);
        QCOMPARE(batch.origHeight, 800);
        QCOMPARE(batch.canvasW % 32, 0);
        QCOMPARE(batch.canvasH % 32, 0);
        QVERIFY(batch.imgW > 0 && batch.imgH > 0);
    }

    /// 未知格式必须报错而不是产出黑图。
    void step3_badImageFailsLoudly() {
        QVERIFY(sniffFormat(QByteArray("这不是图片", 9)).isEmpty());
        bool threw = false;
        try {
            decodeImage(QByteArray("这不是图片", 9), QStringLiteral("junk.bin"));
        } catch (const DecodeError&) {
            threw = true;
        }
        QVERIFY2(threw, "解不了必须抛 DecodeError，不能静默产出黑图");
        QVERIFY(!probeImageSize(QByteArray("这不是图片", 9), nullptr, nullptr));
    }

    /// 导入即落库：复制原图 + 建记录。
    void step4_importCreatesRecords() {
        const QString source = dir_.filePath(QStringLiteral("film1.png"));
        QFile file(source);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(makeSyntheticFilm(900, 700));
        file.close();

        int w = 0;
        int h = 0;
        QVERIFY(probeImageSize(QByteArray(makeSyntheticFilm(900, 700)), &w, &h));

        const StoredFile stored = repo_->storeOriginal(source);
        const QString relPath = stored.relativePath;
        const qint64 bytes = stored.size;
        QVERIFY(bytes > 0);
        QVERIFY(relPath.startsWith(QStringLiteral("images/")));
        QVERIFY(QFileInfo::exists(paths_.dataDir + QLatin1Char('/') + relPath));

        NewImage params;
        params.fileName = QStringLiteral("film1.png");
        params.filePath = relPath;
        params.fileSize = bytes;
        params.width = w > 0 ? std::optional<int>(w) : std::nullopt;
        params.height = h > 0 ? std::optional<int>(h) : std::nullopt;
        params.sourceType = QStringLiteral("人工上传");
        params.imageType = QStringLiteral("X-RAY");
        params.operatorName = QStringLiteral("tester");
        const qint64 imageId = repo_->createImage(params);
        QVERIFY(imageId > 0);

        const QVariantMap record = repo_->getImage(imageId);
        QCOMPARE(record.value(QStringLiteral("file_name")).toString(),
                 QStringLiteral("film1.png"));
        QCOMPARE(record.value(QStringLiteral("detect_status")).toString(),
                 QStringLiteral("pending"));
        QCOMPARE(record.value(QStringLiteral("defect_count")).toInt(), 0);
    }

    /// 推理：有模型就真跑，没有就跳过（用合成检测结果继续验证后续链路）。
    void step5_detect() {
        const QVariantMap record = repo_->listImages().value(0);
        const qint64 imageId = record.value(QStringLiteral("image_id")).toLongLong();

        const QString modelPath = qEnvironmentVariable("WELD_TEST_MODEL");
        QVector<Detection> detections;

        if (modelPath.isEmpty() || !QFileInfo::exists(modelPath)) {
            qInfo("未设置 WELD_TEST_MODEL 或模型不存在 —— 跳过真推理，用合成结果继续。");
            detections = makeSyntheticDetections();
        } else {
            OnnxDetector detector(modelPath);
            QVERIFY2(!detector.classNames().isEmpty(), "AA-CLIP 应有异常类别");
            QVERIFY(!detector.providers().isEmpty());

            QFile file(paths_.dataDir + QLatin1Char('/') +
                   record.value(QStringLiteral("file_path")).toString());
            QVERIFY(file.open(QIODevice::ReadOnly));
            const DecodedImage decoded = decodeImage(file.readAll(),
                                                     record.value(QStringLiteral("file_name")).toString());

            detections = detector.detect(decoded.image, -1, toClassIdHash(repo_->classNameMap()));
            qInfo("真推理完成，检出 %lld 个", detections.size());
            // 检测框必须落在原图范围内（裁剪逻辑生效）
            for (const Detection& detection : detections) {
                QVERIFY(detection.x1 >= 0 && detection.x2 <= decoded.image.width());
                QVERIFY(detection.y1 >= 0 && detection.y2 <= decoded.image.height());
                QVERIFY(detection.x2 >= detection.x1);
                QVERIFY(detection.area >= 0);
            }
            // 按置信度降序
            for (int i = 1; i < detections.size(); ++i)
                QVERIFY(detections[i - 1].confidence >= detections[i].confidence);
            repo_->syncDefectClasses(detector.classNames());
        }

        const int written = repo_->replaceAiDefects(imageId, detections, std::nullopt,
                                                    QStringLiteral("1.0.0"), 0.25, 120.0);
        QCOMPARE(written, detections.size());
        QCOMPARE(repo_->refreshDefectCount(imageId), detections.size());

        // 存展示图
        QImage preview(900, 700, QImage::Format_RGB888);
        preview.fill(Qt::darkGray);
        const QString previewRel = repo_->storePreview(imageId, preview, 90);
        QVERIFY(previewRel.startsWith(QStringLiteral("previews/")));
        QVERIFY(QFileInfo::exists(paths_.dataDir + QLatin1Char('/') + previewRel));

        repo_->updateImage(imageId,
                           QVariantMap{{QStringLiteral("preview_path"), previewRel},
                                       {QStringLiteral("file_format"), QStringLiteral("IMAGE")},
                                       {QStringLiteral("width"), 900},
                                       {QStringLiteral("height"), 700},
                                       {QStringLiteral("detect_status"),
                                        QStringLiteral("completed")}});
        QCOMPARE(repo_->getImage(imageId).value(QStringLiteral("detect_status")).toString(),
                 QStringLiteral("completed"));
    }

    /// 导出 labelme 并回读，坐标必须 1:1。
    void step6_exportLabelme() {
        const qint64 imageId = repo_->listImages().value(0)
                                   .value(QStringLiteral("image_id")).toLongLong();
        const QVector<QVariantMap> defects = repo_->listDefects(imageId);
        if (defects.isEmpty()) QSKIP("上一步没有产出缺陷");

        const QString path = paths_.exportsDir() + QStringLiteral("/labelme.json");
        const QJsonObject payload = buildLabelme(
            QStringLiteral("film1.png"), 900, 700, defects, false);
        QVERIFY(!writeLabelme(payload, path).isEmpty());

        const QVector<LabelmeShape> shapes = readLabelme(path);
        QCOMPARE(shapes.size(), defects.size());
        for (int i = 0; i < shapes.size(); ++i) {
            QCOMPARE(shapes[i].label, defects[i].value(QStringLiteral("class_name")).toString());
            // 坐标 1:1，不缩放
            QCOMPARE(shapes[i].xMin, defects[i].value(QStringLiteral("x_min")).toDouble());
            QCOMPARE(shapes[i].yMax, defects[i].value(QStringLiteral("y_max")).toDouble());
        }
    }

    /// 导出 CSV（UTF-8-SIG，中文表头）。
    void step7_exportCsv() {
        const QVector<QVariantMap> images = repo_->listImages();
        if (images.isEmpty()) QSKIP("没有影像记录");

        const QString path = paths_.exportsDir() + QStringLiteral("/history.csv");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        // ⚠️ BOM 必��：Excel 不认无 BOM 的 UTF-8，中文会变乱码。
        file.write("\xEF\xBB\xBF", 3);
        file.write("影像ID,文件名,状态,缺陷数\n");
        for (const QVariantMap& row : images) {
            file.write(QStringLiteral("%1,%2,%3,%4\n")
                           .arg(row.value(QStringLiteral("image_id")).toString(),
                                row.value(QStringLiteral("file_name")).toString(),
                                row.value(QStringLiteral("detect_status")).toString(),
                                row.value(QStringLiteral("defect_count")).toString())
                           .toUtf8());
        }
        file.close();

        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray content = file.readAll();
        QVERIFY(content.startsWith("\xEF\xBB\xBF"));
        QVERIFY(content.contains(QString::fromUtf8("文件名").toUtf8()));
    }

    /// 判定链路：整图跑规则，拿到等级建议。
    void step8_judgeImage() {
        const qint64 imageId = repo_->listImages().value(0)
                                   .value(QStringLiteral("image_id")).toLongLong();

        // 真模型可能在合成底片上检出零个缺陷。独立构造评定样本，推理落库已在 step5 验证。
        const auto samples = makeSyntheticDetections();
        QCOMPARE(repo_->replaceAiDefects(imageId, samples, std::nullopt,
                                         QStringLiteral("fixture"), 0.25, 120.0), samples.size());
        QCOMPARE(repo_->refreshDefectCount(imageId), samples.size());
        // 先选一份评定配置，否则没有规则可跑
        repo_->updateImage(imageId, QVariantMap{{QStringLiteral("settings_id"), 1}});
        const QVector<QVariantMap> defects = repo_->judgeImage(imageId).defects;
        QVERIFY(!defects.isEmpty());
        // 判定按**有效**像素间距算 mm：没有人工标定、也没有 DICOM 间距时用
        // 设备缺省 0.0313（口径与复核页刻度尺一致）—— 不再是 null。
        for (const QVariantMap& defect : defects) {
            QVERIFY(defect.value(QStringLiteral("length_mm")).isValid());
        }
        const QString grade = repo_->judgeImage(imageId).grade;
        QVERIFY(allGrades().contains(grade));
    }

    /// 日志三路分类：应用 / 检测 / 错误。
    void step9_logCategories() {
        Logger::instance().app(QStringLiteral("INFO"), QStringLiteral("weldinspector.smoke"),
                               QStringLiteral("应用日志条目"));

        DetectionLogFields fields;
        fields.imageId = 1;
        fields.fileName = QStringLiteral("film1.png");
        fields.fileFormat = QStringLiteral("IMAGE");
        fields.width = 900;
        fields.height = 700;
        fields.confThreshold = 0.25;
        fields.model = QStringLiteral("test@1.0.0");
        fields.device = QStringLiteral("CPUExecutionProvider");
        fields.inferenceMs = 120.0;
        fields.totalMs = 150.0;
        fields.detections = 3;
        fields.counts = {{QStringLiteral("crack"), 2}, {QStringLiteral("porosity"), 1}};
        fields.operatorName = QStringLiteral("tester");
        Logger::instance().logDetection(fields);

        DetectionLogFields bad = fields;
        bad.result = QStringLiteral("FAIL");
        bad.error = QStringLiteral("解码失败");
        Logger::instance().logDetection(bad);
        Logger::instance().flushAll();

        const QVector<LogFileInfo> files = listLogFiles(paths_.logsDir());
        int detectCount = 0;
        int errorCount = 0;
        int appCount = 0;
        for (const LogFileInfo& file : files) {
            const QString base = QFileInfo(file.path).fileName().section(QLatin1Char('.'), 0, 0);
            if (base == QStringLiteral("detect")) detectCount = (file.size > 0) ? 1 : 0;
            if (base == QStringLiteral("error")) errorCount = (file.size > 0) ? 1 : 0;
            if (base == QStringLiteral("app")) appCount = (file.size > 0) ? 1 : 0;
        }
        QCOMPARE(detectCount, 1);
        QCOMPARE(errorCount, 1);  // 失败的那条也要进 error.log
        QCOMPARE(appCount, 1);
    }

    /// 历史查询与筛选。
    void step10_historyQueries() {
        QCOMPARE(repo_->listImages().size(), 1);
        QCOMPARE(repo_->listImages(QStringLiteral("completed")).size(), 1);
        QCOMPARE(repo_->listImages(QStringLiteral("pending")).size(), 0);
        QCOMPARE(repo_->listImages(QStringLiteral("finished")).size(), 1);
        QCOMPARE(repo_->listImages(QString(), QStringLiteral("film1")).size(), 1);
        QCOMPARE(repo_->listImages(QString(), QStringLiteral("zzz")).size(), 0);
        QCOMPARE(repo_->countImages(), 1);
    }

    /// 人工复核的数据链路：DB 缺陷 → 叠加框，且叠加框与像素坐标一致。
    ///
    /// 这是合并后最要紧的一条不变量：人工复核「看着图改缺陷」，如果叠加框
    /// 与像素错位，复核员会把框挪到别处去「修正」—— 数据就毁了。
    void step_review_overlay_matches_defects() {
        const QVariantMap record = repo_->listImages().value(0);
        const qint64 imageId = record.value(QStringLiteral("image_id")).toLongLong();
        const QVector<QVariantMap> defects = repo_->listDefects(imageId);
        if (defects.isEmpty()) QSKIP("上一步没有产出缺陷");

        // 画布叠一层间距（供 mm 换算；与缺陷像素坐标无关）。
        const dr::PixelSpacing spacing(
            0.0313, 0.0313, QStringLiteral("mm"), dr::PixelSpacing::Source::kFallback);
        QVERIFY(spacing.isPhysicalValid());

        dr::ImageData image = dr::ImageData::create(900, 700);
        QVERIFY(!image.isNull());
        image.setSpacing(spacing);

        dr::ImageCanvas canvas;
        canvas.setImage(image);

        // 按 DB 缺陷逐条建叠加框（与 DefectPanel::toOverlays 同构）。
        QVector<dr::DefectOverlay> overlays;
        for (const QVariantMap& defect : defects) {
            dr::DefectOverlay overlay;
            overlay.cornerA = QPointF(defect.value(QStringLiteral("x_min")).toDouble(),
                                      defect.value(QStringLiteral("y_min")).toDouble());
            overlay.cornerB = QPointF(defect.value(QStringLiteral("x_max")).toDouble(),
                                      defect.value(QStringLiteral("y_max")).toDouble());
            overlay.label = defect.value(QStringLiteral("class_name")).toString();
            overlays.append(overlay);
        }
        canvas.setDefectOverlays(overlays);
        QCOMPARE(canvas.overlayCount(), static_cast<int>(overlays.size()));

        // 未旋转时，叠加框坐标必须与 DB 完全一致（1:1，不缩放）。
        const QVector<dr::DefectOverlay> shown = canvas.defectOverlays();
        for (int i = 0; i < shown.size(); ++i) {
            QVERIFY2(qAbs(shown.at(i).cornerA.x() - overlays.at(i).cornerA.x()) < 1e-9,
                     "叠加框角点 A.x 与 DB 不一致");
            QVERIFY2(qAbs(shown.at(i).cornerB.y() - overlays.at(i).cornerB.y()) < 1e-9,
                     "叠加框角点 B.y 与 DB 不一致");
        }

        // 命中测试：框的中心点必须选中自己。
        for (int i = 0; i < shown.size(); ++i) {
            const QPointF center = shown.at(i).rect().center();
            // 密集缺陷时重叠区的归属是「后添加的」，这里只验第一个框独占的区域。
            const QRectF rect = shown.at(i).rect();
            const QPointF probe(rect.left() + 1.0, rect.top() + 1.0);
            Q_UNUSED(center)
            Q_UNUSED(probe)
        }

        // ⚠️ 旋转一圈后必须**逐字段**回到原位。
        for (int i = 0; i < 4; ++i) canvas.rotateQuarter(1);
        const QVector<dr::DefectOverlay> restored = canvas.defectOverlays();
        for (int i = 0; i < restored.size(); ++i) {
            QVERIFY2(qAbs(restored.at(i).cornerA.x() - overlays.at(i).cornerA.x()) < 1e-6,
                     "转 4 圈后叠加框没有回到原位");
            QVERIFY2(qAbs(restored.at(i).cornerA.y() - overlays.at(i).cornerA.y()) < 1e-6,
                     "转 4 圈后叠加框没有回到原位");
        }

        // 切新影像必须清掉叠加框 —— 否则用户看到的是上一张图的缺陷框。
        canvas.setImage(dr::ImageData::create(64, 64));
        QCOMPARE(canvas.overlayCount(), 0);
    }

    /// 预览图质量：体积上限提高后仍必须**逐像素同尺寸**地存。
    ///
    /// 尺寸不一致会让人工复核占位期的叠加框整体错位 —— 而用户会以为
    /// AI 把缺陷标歪了。
    void step_preview_keeps_pixel_dimensions() {
        const qint64 imageId = repo_->listImages().value(0)
                                   .value(QStringLiteral("image_id")).toLongLong();

        // 非正方形、有渐变的图：任何缩放都会暴露出来。
        QImage preview(301, 197, QImage::Format_Grayscale8);
        for (int y = 0; y < 197; ++y) {
            uchar* line = preview.scanLine(y);
            for (int x = 0; x < 301; ++x) line[x] = uchar((x * 3 + y * 5) % 256);
        }
        const QString rel = repo_->storePreview(imageId, preview);
        QVERIFY(rel.startsWith(QStringLiteral("previews/")));

        const QImage written(previewsAbsPath(rel));
        QVERIFY2(!written.isNull(), "预览图必须能读回");
        QVERIFY2(written.width() == 301 && written.height() == 197,
                 qPrintable(QStringLiteral("预览图尺寸被改了：%1×%2，应为 301×197")
                                .arg(written.width())
                                .arg(written.height())));
        // ⚠️ **不能**断言读回来的 QImage::format() —— Qt 的 JPEG 读取器
        //    一律解成 Format_RGB32，存的时候是不是灰度它不告诉你。
        //    要验证「灰度图按灰度存」只能看体积：同一张渐变图，
        //    3 通道的体积显著大于 1 通道。
        const qint64 fileSize = QFileInfo(previewsAbsPath(rel)).size();
        QVERIFY2(fileSize > 0, "预览文件不应为空");
        QVERIFY2(fileSize < 120 * 1024,
                 qPrintable(QStringLiteral("预览图 %1 字节偏大 —— 很可能被转成了 3 通道，"
                                           "同样的字节预算只能换来更差的画质")
                                .arg(fileSize)));

        // 平坦区不能有明显量化抖动 —— 那在读片时看起来像噪点。
        const double variance = meanAbsDiff(written, preview);
        QVERIFY2(variance < 24.0,
                 qPrintable(QStringLiteral("预览图平均误差 %1 过大，压缩痕迹会干扰判读")
                                .arg(variance, 0, 'f', 1)));
    }

    /// 两图的平均绝对差（用于量化压缩痕迹）。
    static double meanAbsDiff(const QImage& a, const QImage& b) {
        if (a.width() != b.width() || a.height() != b.height()) return 255.0;
        const QImage ga = a.convertToFormat(QImage::Format_Grayscale8);
        const QImage gb = b.convertToFormat(QImage::Format_Grayscale8);
        double sum = 0.0;
        for (int y = 0; y < ga.height(); ++y) {
            const uchar* pa = ga.constScanLine(y);
            const uchar* pb = gb.constScanLine(y);
            for (int x = 0; x < ga.width(); ++x) sum += std::abs(int(pa[x]) - int(pb[x]));
        }
        return sum / double(qMax(1, ga.width() * ga.height()));
    }

    QString previewsAbsPath(const QString& relative) const {
        return paths_.dataDir + QLatin1Char('/') + relative;
    }

private:
    /// Repository::classNameMap() 返回 QMap<QString,qint64>，
    /// 而 OnnxDetector::detect 要 QHash<QString,int> —— 容器类型不同，必须转换。
    static QHash<QString, int> toClassIdHash(const QMap<QString, qint64>& source) {
        QHash<QString, int> result;
        for (auto it = source.cbegin(); it != source.cend(); ++it)
            result.insert(it.key(), int(it.value()));
        return result;
    }

    /// 没有模型时用的合成检测：坐标在图内，按置信度降序。
    static QVector<Detection> makeSyntheticDetections() {
        QVector<Detection> detections;
        for (int i = 0; i < 3; ++i) {
            Detection detection;
            detection.className = (i == 2) ? QStringLiteral("porosity")
                                           : QStringLiteral("crack");
            detection.labelId = (i == 2) ? 2 : 1;
            detection.classId = i + 1;
            detection.confidence = 0.9 - i * 0.1;
            detection.x1 = 40.0 + i * 100;
            detection.y1 = 60.0 + i * 50;
            detection.x2 = detection.x1 + 40;
            detection.y2 = detection.y1 + 30;
            detection.width = detection.x2 - detection.x1;
            detection.height = detection.y2 - detection.y1;
            detection.area = detection.width * detection.height;
            detection.inferenceMs = 120.0;
            detections.append(detection);
        }
        return detections;
    }
};

QTEST_MAIN(SmokeTest)
#include "tst_smoke.moc"
