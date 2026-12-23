#include <QtTest>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QPainter>
#include <QCryptographicHash>
#include "core/aaclip.h"
#include "core/model_install.h"
#include "core/weld_locator.h"
#include "app/paths.h"

using namespace weld;

class AaClipTest : public QObject {
    Q_OBJECT
    static QJsonObject metadata() {
        return {{"input", QJsonObject{{"name","images"},{"dtype","float32"},{"shape", QJsonArray{1,3,336,336}}}},
                {"outputs", QJsonObject{{"anomaly_score", QJsonArray{1}},
                                         {"anomaly_map", QJsonArray{1,336,336}}}},
                {"image_threshold", 0.45}, {"pixel_threshold", QJsonValue::Null},
                {"evaluation_unit", "tiles"},
                {"preprocessing",QJsonObject{{"color","RGB"},{"size",336},
                    {"resize","aspect preserving, PIL bicubic"},{"rounding","Python round"},
                    {"padding","centered"},{"padding_rgb",QJsonArray{123,117,104}},
                    {"scale","divide by 255"},{"mean",QJsonArray{.48145466,.4578275,.40821073}},
                    {"std",QJsonArray{.26862954,.26130258,.27577711}}}}};
    }
private slots:
    void fullImagePipeline() {
        const auto modelDir=qEnvironmentVariable("WELD_PIPELINE_TEST_MODELS");
        const auto sample=qEnvironmentVariable("WELD_PIPELINE_TEST_IMAGE");
        if(modelDir.isEmpty() || sample.isEmpty()) QSKIP("Optional two-weld integration fixture");
        const QImage source(sample);
        QVERIFY(!source.isNull());
        const bool horizontal=source.width()>=source.height();
        const QPoint offset(horizontal ? source.width() : 0, horizontal ? 0 : source.height());
        QImage pair(source.width()+offset.x(),source.height()+offset.y(),QImage::Format_RGB32);
        QPainter painter(&pair);
        painter.drawImage(QPoint(),source);
        painter.drawImage(offset,source);
        painter.end();
        WeldLocator locator(modelDir+"/weld_obb.onnx");
        OnnxDetector detector(modelDir+"/faster_rcnn_best.onnx");
        int count=0;
        const auto results=locator.detect(pair,detector,-1,{},&count);
        QCOMPARE(count,2);
        QSet<int> seams;
        bool first=false,second=false;
        for(const auto& d:results) {
            seams.insert(d.weldIndex);
            QVERIFY(d.x1>=0 && d.y1>=0 && d.x2<=pair.width() && d.y2<=pair.height());
            first |= horizontal ? d.x2<source.width() : d.y2<source.height();
            second |= horizontal ? d.x1>source.width() : d.y1>source.height();
        }
        QCOMPARE(seams.size(),2);
        QVERIFY(first && second);
        QImage blank(512,512,QImage::Format_Grayscale8);
        blank.fill(0);
        QVERIFY_EXCEPTION_THROWN(locator.detect(blank,detector,-1,{},&count),InferError);
        QCOMPARE(count,0);
    }
    void multipleWeldsAndInverseMapping() {
        // 80x40 -> 32x16, with eight padding rows above and below.
        const float boxes[] = {8,8,24, 16,16,16, 8,8,8, 4,4,4,
                               .9f,.8f,.7f, 0,0,1.5707963f};
        const auto regions=decodeWelds(boxes,3,{80,40},32,.25,.7);
        QCOMPARE(regions.size(),2);
        QCOMPARE(regions[0].size,QSize(20,10));
        QCOMPARE(regions[1].size,QSize(20,10));
        QImage gray(80,40,QImage::Format_Grayscale8);
        gray.fill(127);
        QCOMPARE(regions[0].crop(gray).size(),QSize(20,10));
        Detection d;
        d.x2=19; d.y2=9;
        QVERIFY(regions[0].mapDetection(d,gray.size()));
        QCOMPARE(d.x1,10.);
        QCOMPARE(d.y1,15.);
        QCOMPARE(d.x2,30.);
        QCOMPARE(d.y2,25.);
        d.x1=d.y1=0; d.x2=19; d.y2=9;
        QVERIFY(regions[1].mapDetection(d,gray.size()));
        QVERIFY(std::abs(d.x1-55)<.001 && std::abs(d.y1-10)<.001);
        QVERIFY(decodeWelds(boxes,3,gray.size(),32,.99,.7).isEmpty());
    }
    void fasterMetadata() {
        QJsonObject meta{{"model_type", "faster_rcnn"},
                         {"class_names", QJsonArray{"crack", "lack_of_fusion"}}};
        const auto model = ModelConfig::fromJson(meta);
        QVERIFY(!model.clip);
        QCOMPARE(model.threshold(), 0.5);
        QCOMPARE(model.classes, QStringList({"crack", "lack_of_fusion"}));
        meta["class_names"] = QJsonArray{"crack", "crack"};
        QVERIFY_EXCEPTION_THROWN(ModelConfig::fromJson(meta), InferError);
        meta.remove("class_names");
        QVERIFY_EXCEPTION_THROWN(ModelConfig::fromJson(meta), InferError);
    }

    void metadataFallbackAndMissingThreshold() {
        QTemporaryDir dir;
        QFile f(dir.filePath("metadata.json"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QJsonDocument(metadata()).toJson()); f.close();
        auto config = AaClipConfig::fromJson(readModelMetadata(dir.filePath("model.onnx")));
        QCOMPARE(config.imageThreshold, 0.45);
        QVERIFY(!config.pixelThreshold.has_value());
        QCOMPARE(classNamesFromSidecar(dir.filePath("model.onnx")),
                 QStringList{QStringLiteral("异常（待定位）")});
        auto invalid = metadata(); invalid.remove("image_threshold");
        QVERIFY_EXCEPTION_THROWN(AaClipConfig::fromJson(invalid), InferError);
        invalid = metadata(); invalid["pixel_threshold"] = -0.1;
        QVERIFY_EXCEPTION_THROWN(AaClipConfig::fromJson(invalid), InferError);
    }
    void importMetadataReplacesStaleSidecar() {
        QTemporaryDir dir;
        QDir(dir.path()).mkdir("source"); QDir(dir.path()).mkdir("target");
        const QString src = dir.filePath("source/model.onnx");
        const QString dst = dir.filePath("target/model.onnx");
        QFile f(dir.filePath("source/metadata.json"));
        QVERIFY(f.open(QIODevice::WriteOnly)); f.write(QJsonDocument(metadata()).toJson()); f.close();
        QString error;
        QVERIFY2(copyModelMetadata(src, dst, &error), qPrintable(error));
        QCOMPARE(AaClipConfig::fromJson(readModelMetadata(dst)).imageThreshold, 0.45);
        auto newer = metadata(); newer["image_threshold"] = 0.6;
        QVERIFY(f.open(QIODevice::WriteOnly|QIODevice::Truncate));
        f.write(QJsonDocument(newer).toJson()); f.close();
        QVERIFY2(copyModelMetadata(src, dst, &error), qPrintable(error));
        QCOMPARE(AaClipConfig::fromJson(readModelMetadata(dst)).imageThreshold, 0.6);
    }
    void clipPaddingAndNormalization() {
        QImage image(4,2,QImage::Format_RGB888); image.fill(QColor(255,255,255));
        auto batch = preprocessAaClip(image);
        QCOMPARE(batch.canvasW,336); QCOMPARE(batch.imgH,168); QCOMPARE(batch.padTop,84);
        const float* p = batch.data();
        QVERIFY(std::abs(p[0] - (123.f/255.f-.48145466f)/.26862954f) < 1e-6f);
        QVERIFY(std::abs(p[84*336] - (1.f-.48145466f)/.26862954f) < 1e-6f);
        QVERIFY_EXCEPTION_THROWN(preprocessAaClip(QImage()), InferError);
    }
    void tilesCoverBothEnds() {
        const auto tiles = aaClipTiles(QSize(11,4),true);
        QCOMPARE(tiles, QVector<QRect>({{0,0,4,4},{3,0,4,4},{6,0,4,4},{7,0,4,4}}));
        QCOMPARE(aaClipTiles(QSize(4,11),true).last(), QRect(0,7,4,4));
        QCOMPARE(aaClipTiles(QSize(11,4),false), QVector<QRect>({{0,0,11,4}}));
    }
    void uncalibratedUsesWholeTileAndImageThreshold() {
        QImage image(8,4,QImage::Format_RGB888); image.fill(Qt::black);
        auto batch = preprocessAaClip(image);
        auto config = AaClipConfig::fromJson(metadata());
        QVector<float> heat(336*336,0.9f);
        QVERIFY(aaClipRegions(.44,heat,batch,config,-1,{}).isEmpty());
        auto rows = aaClipRegions(.46,heat,batch,config,-1,{{QStringLiteral("异常（待定位）"),7}});
        QCOMPARE(rows.size(),1); QCOMPARE(rows[0].classId,7);
        QCOMPARE(rows[0].x2,8.); QCOMPARE(rows[0].y2,4.);
        QCOMPARE(rows[0].className,QStringLiteral("异常（待定位）"));
        QVERIFY(aaClipRegions(.46,heat,batch,config,.5,{}).isEmpty());
    }
    void heatRegionsExcludePaddingAndMapToOriginal() {
        QImage image(8,4,QImage::Format_RGB888); image.fill(Qt::black);
        const auto batch = preprocessAaClip(image);
        auto meta=metadata(); meta["pixel_threshold"] = .7;
        auto config = AaClipConfig::fromJson(meta);
        QVector<float> heat(336*336,0.f);
        heat[0] = 1.f; // Padding must never become a defect.
        for(int y=126;y<168;++y) for(int x=84;x<126;++x) heat[y*336+x]=.9f;
        auto rows=aaClipRegions(.8,heat,batch,config,-1,{});
        QCOMPARE(rows.size(),1);
        QCOMPARE(rows[0].x1,2.); QCOMPARE(rows[0].y1,1.);
        QCOMPARE(rows[0].x2,3.); QCOMPARE(rows[0].y2,2.);
        QVERIFY_EXCEPTION_THROWN(aaClipRegions(.8,{},batch,config,-1,{}),InferError);
    }
    void percentileNormalizationKeepsDegenerateImages() {
        QImage image(100,1,QImage::Format_RGB888);
        for(int x=0;x<100;++x) image.setPixelColor(x,0,QColor(x,x,x));
        const auto scaled=normalizeAaClipImage(image);
        QCOMPARE(scaled.pixelColor(0,0).red(),0);
        QCOMPARE(scaled.pixelColor(99,0).red(),255);
        image.fill(QColor(73,73,73));
        QCOMPARE(normalizeAaClipImage(image),image);
    }
    void bicubicMatchesPillowReference() {
        QImage image(5,3,QImage::Format_RGB888);
        for(int y=0;y<3;++y)for(int x=0;x<5;++x)
            image.setPixelColor(x,y,QColor((x*67+y*39)%256,(x*67+y*39+29)%256,(x*67+y*39+58)%256));
        // Pillow 11: both downsampling and upsampling, including edge clipping.
        const QVector<int> expected={20,48,86,140,175,134,91,131,34,27,57,93,148,170,143,99,117,41,43,77,109,167,156,167,122,79,57,63,100,129,183,148,177,134,48,77,86,120,149,175,164,132,103,60,97,106,136,165,161,183,79,65,83,113,115,143,172,156,191,58,51,91,120};
        const auto scaled=resizeLikePilBicubic(image,3,7);
        for(int y=0;y<7;++y)for(int x=0;x<9;++x)
            QVERIFY(std::abs(int(scaled.constScanLine(y)[x])-expected[y*9+x])<=1);
    }
    void actualModelInference() {
        const auto model=qEnvironmentVariable("WELD_TEST_MODEL");
        if(model.isEmpty())QSKIP("Set WELD_TEST_MODEL for actual AA-CLIP inference");
        OnnxDetector detector(model);
        const auto config=AaClipConfig::fromJson(readModelMetadata(model));
        QImage image(336,336,QImage::Format_RGB888);image.fill(QColor(128,128,128));
        const auto detections=detector.detect(image,0.0);
        bool countOk=false;
        const int referenceCount=qEnvironmentVariable("WELD_AACLIP_REF_COUNT").toInt(&countOk);
        if(countOk)QCOMPARE(detections.size(),referenceCount);
        for(const auto& d:detections) {
            QCOMPARE(d.className,config.className());
            QVERIFY(d.x1>=0 && d.y1>=0 && d.x2<=336 && d.y2<=336);
        }
        if(!config.pixelThreshold) {
            QCOMPARE(detections.size(),1);
            QCOMPARE(detections[0].x2,336.);QCOMPARE(detections[0].y2,336.);
        }
        bool ok=false;
        const double expected=qEnvironmentVariable("WELD_AACLIP_REF_SCORE").toDouble(&ok);
        if(ok && !config.pixelThreshold)QVERIFY(std::abs(detections[0].confidence-expected)<2e-5);
    }
    void bicubicFixedPointParity() {
        QImage image(160,160,QImage::Format_RGB888);
        for(int y=0;y<160;++y)for(int x=0;x<160;++x) {
            int v=(x*19+y*7)%256;image.setPixelColor(x,y,QColor(v,v,v));
        }
        const auto scaled=resizeLikePilBicubic(image,336,336);
        QByteArray bytes;
        for(int y=0;y<336;++y)bytes.append(reinterpret_cast<const char*>(scaled.constScanLine(y)),336*3);
        QCOMPARE(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex(),
                 QByteArray("2acfdde3ce124e9d9fce90b122a5f0e710827a8e1007365350466cd10597e71b"));
    }
    void unsupportedPreprocessingRejected() {
        auto meta=metadata();
        auto prep=meta["preprocessing"].toObject();prep["mean"]=QJsonArray{0.,0.,0.};meta["preprocessing"]=prep;
        QVERIFY_EXCEPTION_THROWN(AaClipConfig::fromJson(meta),InferError);
    }
    void rejectedImportPreservesExistingFile() {
        QTemporaryDir dir;
        const auto paths=AppPaths::create(dir.filePath("data"));
        QDir().mkpath(paths.modelsDir);
        const auto target=paths.modelsDir+QStringLiteral("/model.onnx");
        QFile existing(target);QVERIFY(existing.open(QIODevice::WriteOnly));existing.write("keep-existing");existing.close();
        const auto source=dir.filePath("model.onnx");
        QFile bad(source);QVERIFY(bad.open(QIODevice::WriteOnly));bad.write("invalid-onnx");bad.close();
        QFile sidecar(dir.filePath("model.json"));QVERIFY(sidecar.open(QIODevice::WriteOnly));
        sidecar.write(QJsonDocument(metadata()).toJson());sidecar.close();
        const auto result=installModel(source,paths);
        QVERIFY(!result.ok);
        QVERIFY(existing.open(QIODevice::ReadOnly));QCOMPARE(existing.readAll(),QByteArray("keep-existing"));
    }
    void fusedOverlapProducesOneRegion() {
        QImage tile(4,4,QImage::Format_RGB888);tile.fill(Qt::black);
        auto batch=preprocessAaClip(tile);
        QVector<float> left(336*336,.1f),right(336*336,.1f);
        // Both windows see the same two original pixels in the overlap.
        for(int y=84;y<168;++y) {
            for(int x=168;x<336;++x)left[y*336+x]=.9f;
            for(int x=0;x<168;++x)right[y*336+x]=.9f;
        }
        AaClipHeatmapFusion fusion(QSize(6,4));
        fusion.add(QRect(0,0,4,4),batch,left,.8);
        fusion.add(QRect(2,0,4,4),batch,right,.7);
        auto meta=metadata();meta["pixel_threshold"]=.7;
        const auto rows=fusion.regions(AaClipConfig::fromJson(meta),-1,{});
        QCOMPARE(rows.size(),1);
        QCOMPARE(rows[0].x1,2.);QCOMPARE(rows[0].x2,4.);
        QCOMPARE(rows[0].y1,1.);QCOMPARE(rows[0].y2,2.);
        QVERIFY(std::abs(rows[0].confidence-.9)<1e-6);
    }
    void fusedAverageIncludesLowScoreWindows() {
        QImage image(4,4,QImage::Format_RGB888);image.fill(Qt::black);
        const auto batch=preprocessAaClip(image);
        AaClipHeatmapFusion fusion(QSize(6,4));
        fusion.add({0,0,4,4},batch,QVector<float>(336*336,.9f),.8);
        fusion.add({2,0,4,4},batch,QVector<float>(336*336,.1f),.1);
        const auto heat=fusion.averaged();
        QVERIFY(std::abs(heat[2]-.5f)<1e-6f);
        auto meta=metadata();meta["pixel_threshold"]=.7;
        const auto rows=fusion.regions(AaClipConfig::fromJson(meta),-1,{});
        QCOMPARE(rows.size(),1);QCOMPARE(rows[0].x2,2.);
        QVERIFY(fusion.regions(AaClipConfig::fromJson(meta),.9,{}).isEmpty());
    }
    void fusionRemovesPaddingAndInterpolatesFloatHeat() {
        QImage image(3,2,QImage::Format_RGB888);image.fill(Qt::black);
        const auto batch=preprocessAaClip(image);
        QVector<float> heat(336*336,10.f); // Padding must be cropped before interpolation.
        for(int y=0;y<batch.imgH;++y)for(int x=0;x<batch.imgW;++x)
            heat[(y+batch.padTop)*336+x+batch.padLeft]=float(x+2*y)/1000.f;
        AaClipHeatmapFusion fusion(image.size());
        fusion.add(QRect(QPoint(0,0),image.size()),batch,heat,.8);
        const auto native=fusion.averaged();
        // align_corners=false samples x=55.5,167.5,279.5 and y=55.5,167.5.
        const QVector<float> expected{.1665f,.2785f,.3905f,.3905f,.5025f,.6145f};
        for(int i=0;i<native.size();++i)QVERIFY(std::abs(native[i]-expected[i])<1e-6f);
    }
    void fusionRejectsMissingCoverageAndBadWindow() {
        QImage image(4,4,QImage::Format_RGB888);image.fill(Qt::black);
        auto batch=preprocessAaClip(image);
        AaClipHeatmapFusion fusion(QSize(6,4));
        fusion.add({0,0,4,4},batch,QVector<float>(336*336,.8f),.9);
        QVERIFY_EXCEPTION_THROWN(fusion.averaged(),InferError);
        QVERIFY_EXCEPTION_THROWN(fusion.add({3,0,4,4},batch,QVector<float>(336*336,.8f),.9),InferError);
        QVERIFY_EXCEPTION_THROWN(fusion.add({2,0,4,4},batch,{},.9),InferError);
    }
    void fusedSmallComponentsStayDistinctAndSortByPeak() {
        QImage image(4,4,QImage::Format_RGB888);image.fill(Qt::black);
        const auto batch=preprocessAaClip(image);
        QVector<float> heat(336*336,.1f);
        for(int y=0;y<84;++y)for(int x=0;x<84;++x)heat[y*336+x]=.8f;
        for(int y=252;y<336;++y)for(int x=252;x<336;++x)heat[y*336+x]=.95f;
        AaClipHeatmapFusion fusion(image.size());fusion.add({0,0,4,4},batch,heat,.9);
        auto meta=metadata();meta["pixel_threshold"]=double(.8f);
        const auto rows=fusion.regions(AaClipConfig::fromJson(meta),-1,{{QStringLiteral("异常"),7}});
        QCOMPARE(rows.size(),2);QCOMPARE(rows[0].classId,7);
        QCOMPARE(rows[0].x1,3.);QCOMPARE(rows[0].y1,3.);
        QCOMPARE(rows[1].x1,0.);QCOMPARE(rows[1].y1,0.);
        QCOMPARE(rows[1].area,1.); // Do not silently discard small defects.
        QVERIFY(rows[0].confidence>rows[1].confidence);
    }
};
QTEST_MAIN(AaClipTest)
#include "tst_aaclip.moc"
