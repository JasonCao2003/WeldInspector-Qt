#include "core/aaclip.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#include <limits>

namespace weld {
namespace {
// 返回 ONNX 模型元数据 JSON 的路径（同名 .json 优先，否则用 metadata.json）
QString metadataPath(const QString& onnxPath) {
    const QFileInfo info(onnxPath);
    const auto named = info.absolutePath()+QLatin1Char('/')+info.completeBaseName()+QStringLiteral(".json");
    return QFileInfo::exists(named) ? named : info.absolutePath()+QStringLiteral("/metadata.json");
}
// 按 Python round / NumPy rint 规则取整（四舍六入五成双，与进程舍入模式无关）
int pythonRound(double v) {
    const double lo = std::floor(v), fraction = v-lo;
    return int(lo + ((fraction>.5 || (fraction==.5 && std::fmod(lo,2.)!=0)) ? 1 : 0));
}
// 校验并返回 AA-CLIP 元数据里 0~1 的阈值数值
double thresholdValue(const QJsonValue& value, const char* name) {
    if (!value.isDouble() || !std::isfinite(value.toDouble()) || value.toDouble()<0 || value.toDouble()>1)
        throw InferError(QStringLiteral("AA-CLIP 元数据 %1 必须是 0~1 的数值").arg(QLatin1String(name)));
    return value.toDouble();
}
}

// 读取并解析 ONNX 同目录的模型元数据 JSON
QJsonObject readModelMetadata(const QString& onnxPath) {
    QFile file(metadataPath(onnxPath));
    if (!file.open(QIODevice::ReadOnly))
        throw InferError(QStringLiteral("找不到模型元数据：请将同名 .json 或导出的 metadata.json 与 ONNX 放在一起"));
    QJsonParseError error;
    const auto doc=QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error!=QJsonParseError::NoError || !doc.isObject())
        throw InferError(QStringLiteral("模型元数据 JSON 无效：%1").arg(file.fileName()));
    return doc.object();
}

// 把源模型的元数据复制到目标模型旁，失败时把原因写回 error
bool copyModelMetadata(const QString& sourceOnnx, const QString& targetOnnx, QString* error) {
    try {
        const auto metadata=readModelMetadata(sourceOnnx);
        ModelConfig::fromJson(metadata);
        const QFileInfo info(targetOnnx);
        const auto target=info.absolutePath()+QLatin1Char('/')+info.completeBaseName()+QStringLiteral(".json");
        if (QFileInfo(metadataPath(sourceOnnx)).absoluteFilePath()==QFileInfo(target).absoluteFilePath()) return true;
        QSaveFile file(target);
        const auto bytes=QJsonDocument(metadata).toJson();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit())
            throw InferError(QStringLiteral("保存模型元数据失败：%1").arg(target));
        return true;
    } catch (const std::exception& e) {
        if (error) *error=QString::fromUtf8(e.what());
        return false;
    }
}

// 从元数据解析模型配置（区分 Faster R-CNN 与 AA-CLIP）
ModelConfig ModelConfig::fromJson(const QJsonObject& meta) {
    ModelConfig result;
    if (meta.value("model_type").toString() == "faster_rcnn") {
        for (const auto& value : meta.value("class_names").toArray()) {
            const auto name = value.toString().trimmed();
            if (name.isEmpty() || result.classes.contains(name))
                throw InferError(QStringLiteral("Faster R-CNN 类别名不能为空或重复"));
            result.classes.append(name);
        }
        if (result.classes.isEmpty())
            throw InferError(QStringLiteral("Faster R-CNN 需要非空的 class_names 数组"));
    } else {
        result.clip = AaClipConfig::fromJson(meta);
        result.classes = {result.clip->className()};
    }
    return result;
}

// 从元数据解析 AA-CLIP 配置，并校验输出、输入与预处理参数
AaClipConfig AaClipConfig::fromJson(const QJsonObject& meta) {
    const auto outputs=meta.value(QStringLiteral("outputs")).toObject();
    const auto input=meta.value(QStringLiteral("input")).toObject();
    if (outputs.value(QStringLiteral("anomaly_score")).toArray()!=QJsonArray{1} ||
        outputs.value(QStringLiteral("anomaly_map")).toArray()!=QJsonArray{1,336,336} ||
        input.value(QStringLiteral("shape")).toArray()!=QJsonArray{1,3,336,336} ||
        input.value(QStringLiteral("name")).toString()!=QStringLiteral("images") ||
        input.value(QStringLiteral("dtype")).toString()!=QStringLiteral("float32"))
        throw InferError(QStringLiteral("只支持 336×336 的 AA-CLIP 异常检测模型及其导出元数据"));
    AaClipConfig result;
    result.imageThreshold=thresholdValue(meta.value(QStringLiteral("image_threshold")),"image_threshold");
    const auto pixel=meta.value(QStringLiteral("pixel_threshold"));
    if (!pixel.isNull() && !pixel.isUndefined()) result.pixelThreshold=thresholdValue(pixel,"pixel_threshold");
    const auto view=meta.value(QStringLiteral("evaluation_unit")).toString();
    if (view!=QStringLiteral("tiles") && view!=QStringLiteral("tile") && view!=QStringLiteral("full"))
        throw InferError(QStringLiteral("AA-CLIP evaluation_unit 必须是 tiles 或 full"));
    result.tiled=view!=QStringLiteral("full");
    const auto prep=meta.value(QStringLiteral("preprocessing")).toObject();
    auto matches=[](const QJsonValue& value, const QJsonArray& expected) {
        const auto actual=value.toArray();
        if(actual.size()!=expected.size())return false;
        for(int i=0;i<actual.size();++i)
            if(!actual[i].isDouble() || std::abs(actual[i].toDouble()-expected[i].toDouble())>1e-8)return false;
        return true;
    };
    if(prep.value(QStringLiteral("color")).toString()!=QStringLiteral("RGB") ||
       prep.value(QStringLiteral("size")).toInt()!=336 ||
       prep.value(QStringLiteral("resize")).toString()!=QStringLiteral("aspect preserving, PIL bicubic") ||
       prep.value(QStringLiteral("rounding")).toString()!=QStringLiteral("Python round") ||
       prep.value(QStringLiteral("padding")).toString()!=QStringLiteral("centered") ||
       prep.value(QStringLiteral("scale")).toString()!=QStringLiteral("divide by 255") ||
       !matches(prep.value(QStringLiteral("padding_rgb")),QJsonArray{123,117,104}) ||
       !matches(prep.value(QStringLiteral("mean")),QJsonArray{.48145466,.4578275,.40821073}) ||
       !matches(prep.value(QStringLiteral("std")),QJsonArray{.26862954,.26130258,.27577711}))
        throw InferError(QStringLiteral("AA-CLIP 元数据的预处理参数与当前 CLIP 实现不匹配"));
    const auto mode=prep.value(QStringLiteral("intensity_normalization")).toString();
    if (!mode.isEmpty() && mode!=QStringLiteral("none") && mode!=QStringLiteral("full_weld_p1_p99"))
        throw InferError(QStringLiteral("不支持的 AA-CLIP 亮度标准化方式：%1").arg(mode));
    result.percentileNormalize=mode==QStringLiteral("full_weld_p1_p99") ||
        (mode.isEmpty() && meta.value(QStringLiteral("training_config")).toObject()
            .value(QStringLiteral("data_root")).toString().contains(QStringLiteral("weld_shared_p1p99_")));
    return result;
}

// 返回 AA-CLIP 的类别名（有像素阈值时是「异常」，否则是「异常（待定位）」）
QString AaClipConfig::className() const {
    return pixelThreshold ? QStringLiteral("异常") : QStringLiteral("异常（待定位）");
}

// 生成 AA-CLIP 的切片窗口列表（整图或按 75% 步进重叠切片）
QVector<QRect> aaClipTiles(QSize size, bool tiled) {
    if (size.isEmpty()) throw InferError(QStringLiteral("AA-CLIP 输入图像为空"));
    if (!tiled) return {QRect(QPoint(0,0),size)};
    const int side=std::min(size.width(),size.height());
    const int stride=std::max(1,pythonRound(side*.75));
    auto positions=[&](int length) {
        QVector<int> values;
        for (int v=0;v<=length-side;v+=stride) values.append(v);
        if (values.last()!=length-side) values.append(length-side);
        return values;
    };
    QVector<QRect> tiles;
    for (int y:positions(size.height())) for (int x:positions(size.width())) tiles.append({x,y,side,side});
    return tiles;
}

// 对灰度焊缝图做 p1/p99 亮度标准化（此模型要求灰度输入）
QImage normalizeAaClipImage(const QImage& image) {
    QImage rgb=image.convertToFormat(QImage::Format_RGB888);
    if (rgb.isNull()) throw InferError(QStringLiteral("AA-CLIP 输入图像为空"));
    std::array<qint64,256> histogram{};
    for(int y=0;y<rgb.height();++y) {
        const auto* row=rgb.constScanLine(y);
        for(int x=0;x<rgb.width();++x) {
            const auto* p=row+x*3;
            if(p[0]!=p[1] || p[1]!=p[2])
                throw InferError(QStringLiteral("此 AA-CLIP 模型的 p1/p99 标准化要求灰度焊缝图像"));
            ++histogram[p[0]];
        }
    }
    const qint64 count=qint64(rgb.width())*rgb.height();
    auto order=[&](qint64 index) {
        qint64 acc=0;
        for(int i=0;i<256;++i) {acc+=histogram[i];if(acc>index)return double(i);}
        return 255.;
    };
    auto percentile=[&](double q) {
        double rank=(count-1)*q;
        return order(qint64(std::floor(rank)))*(1-(rank-std::floor(rank)))+
               order(qint64(std::ceil(rank)))*(rank-std::floor(rank));
    };
    const double lo=percentile(.01),hi=percentile(.99);
    if(hi<=lo)return rgb;
    std::array<uchar,256> lut{};
    for(int i=0;i<256;++i)lut[i]=uchar(pythonRound(std::clamp((i-lo)/(hi-lo),0.,1.)*255));
    for(int y=0;y<rgb.height();++y) {
        auto* row=rgb.scanLine(y);
        for(int x=0;x<rgb.width()*3;++x)row[x]=lut[row[x]];
    }
    return rgb;
}

// 把图像缩放到 336×336 画布并做 CLIP 均值方差标准化，生成输入张量
PreprocessResult preprocessAaClip(const QImage& image) {
    if(image.isNull())throw InferError(QStringLiteral("AA-CLIP 输入图像为空"));
    PreprocessResult b;
    b.origWidth=image.width(); b.origHeight=image.height();
    const double scale=336./std::max(image.width(),image.height());
    b.imgW=std::max(1,pythonRound(image.width()*scale)); b.imgH=std::max(1,pythonRound(image.height()*scale));
    b.canvasW=b.canvasH=336;
    b.padLeft=(336-b.imgW)/2; b.padTop=(336-b.imgH)/2; b.aaClip=true;
    const auto rgb=resizeLikePilBicubic(image,b.imgW,b.imgH);
    b.images=QByteArray(3*336*336*int(sizeof(float)),'\0'); b.tensorBytes=b.images.size();
    auto* tensor=reinterpret_cast<float*>(b.images.data());
    constexpr float mean[]={.48145466f,.4578275f,.40821073f};
    constexpr float stddev[]={.26862954f,.26130258f,.27577711f};
    constexpr int padding[]={123,117,104};
    for(int c=0;c<3;++c)for(int y=0;y<336;++y)for(int x=0;x<336;++x) {
        int v=padding[c];
        if(x>=b.padLeft && x<b.padLeft+b.imgW && y>=b.padTop && y<b.padTop+b.imgH)
            v=rgb.constScanLine(y-b.padTop)[(x-b.padLeft)*3+c];
        tensor[c*336*336+y*336+x]=(float(v)/255.f-mean[c])/stddev[c];
    }
    return b;
}

namespace {
// 校验 AA-CLIP 预处理参数与热力图形状是否合法
void validateWindow(const PreprocessResult& b, const QVector<float>& heat, double score) {
    if(!b.aaClip || b.canvasW!=336 || b.canvasH!=336 || heat.size()!=336*336 ||
       b.imgW<=0 || b.imgH<=0 || b.origWidth<=0 || b.origHeight<=0 || b.padLeft<0 || b.padTop<0 ||
       b.padLeft+b.imgW>336 || b.padTop+b.imgH>336 || !std::isfinite(score))
        throw InferError(QStringLiteral("AA-CLIP 输出形状或预处理参数无效"));
    if(!std::all_of(heat.cbegin(),heat.cend(),[](float f){return std::isfinite(f);}))
        throw InferError(QStringLiteral("AA-CLIP 热力图包含无效数值"));
}
}

// 构造按图像尺寸分配累计缓冲区的热力图融合器
AaClipHeatmapFusion::AaClipHeatmapFusion(QSize imageSize) : size_(imageSize) {
    const qint64 count=qint64(size_.width())*size_.height();
    if(size_.isEmpty() || count>std::numeric_limits<int>::max())
        throw InferError(QStringLiteral("AA-CLIP 融合图像尺寸无效或过大，请裁剪焊缝区域"));
    sums_=QVector<float>(int(count),0.f);
    coverage_=QVector<quint16>(int(count),0);
}

// 把单个窗口的热力图双线性重采样累加进全图（去掉填充后按覆盖求平均）
void AaClipHeatmapFusion::add(const QRect& tile, const PreprocessResult& b,
                             const QVector<float>& heat, double imageScore) {
    validateWindow(b,heat,imageScore);
    if(tile.size()!=QSize(b.origWidth,b.origHeight) ||
       !QRect(QPoint(0,0),size_).contains(tile))
        throw InferError(QStringLiteral("AA-CLIP 窗口超出原图范围或尺寸不匹配"));
    for(int y=0;y<tile.height();++y) {
        const double sy=std::clamp((y+.5)*b.imgH/tile.height()-.5,0.,double(b.imgH-1));
        const int y0=int(sy),y1=std::min(y0+1,b.imgH-1);
        const float wy=float(sy-y0);
        for(int x=0;x<tile.width();++x) {
            const double sx=std::clamp((x+.5)*b.imgW/tile.width()-.5,0.,double(b.imgW-1));
            const int x0=int(sx),x1=std::min(x0+1,b.imgW-1);
            const float wx=float(sx-x0);
            const auto sample=[&](int px,int py){return heat[(py+b.padTop)*336+px+b.padLeft];};
            const float top=sample(x0,y0)*(1.f-wx)+sample(x1,y0)*wx;
            const float bottom=sample(x0,y1)*(1.f-wx)+sample(x1,y1)*wx;
            const int index=(tile.y()+y)*size_.width()+tile.x()+x;
            if(coverage_[index]==std::numeric_limits<quint16>::max())
                throw InferError(QStringLiteral("AA-CLIP 窗口重复覆盖过多"));
            sums_[index]+=top*(1.f-wy)+bottom*wy;
            ++coverage_[index];
        }
    }
    imageScore_=std::max(imageScore_,imageScore);
}

// 返回按覆盖次数求平均后的全图热力图
QVector<float> AaClipHeatmapFusion::averaged() const {
    QVector<float> result(sums_.size());
    for(int i=0;i<sums_.size();++i) {
        if(!coverage_[i])throw InferError(QStringLiteral("AA-CLIP 窗口未完整覆盖原图"));
        result[i]=sums_[i]/coverage_[i];
    }
    return result;
}

// 按像素阈值在融合热力图上做连通域生成检测框（图像分数低于阈值时返回空）
QVector<Detection> AaClipHeatmapFusion::regions(const AaClipConfig& config, double threshold,
                                             const QHash<QString,int>& classIds) const {
    if(!config.pixelThreshold)throw InferError(QStringLiteral("融合定位需要校准后的像素阈值"));
    if(threshold<0)threshold=config.imageThreshold;
    thresholdValue(QJsonValue(threshold),"image_threshold");
    thresholdValue(QJsonValue(*config.pixelThreshold),"pixel_threshold");
    const auto heat=averaged();
    QVector<Detection> results;
    if(imageScore_<threshold)return results;
    std::vector<bool> visited(size_t(heat.size()),false);
    std::vector<int> queue;
    for(int y=0;y<size_.height();++y)for(int x=0;x<size_.width();++x) {
        const int start=y*size_.width()+x;
        if(visited[start] || heat[start]<*config.pixelThreshold)continue;
        queue.clear();queue.push_back(start);visited[start]=true;
        int minX=x,maxX=x,minY=y,maxY=y;
        double peak=heat[start];
        for(size_t i=0;i<queue.size();++i) {
            const int cy=queue[i]/size_.width(),cx=queue[i]%size_.width();
            minX=std::min(minX,cx);maxX=std::max(maxX,cx);minY=std::min(minY,cy);maxY=std::max(maxY,cy);
            peak=std::max(peak,double(heat[queue[i]]));
            for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx) {
                const int nx=cx+dx,ny=cy+dy;
                if(nx<0 || nx>=size_.width() || ny<0 || ny>=size_.height())continue;
                const int index=ny*size_.width()+nx;
                if(!visited[index] && heat[index]>=*config.pixelThreshold) {visited[index]=true;queue.push_back(index);}
            }
        }
        Detection d;
        d.className=config.className(); d.labelId=1; d.classId=classIds.value(d.className,1);
        d.confidence=peak;
        d.x1=minX;d.x2=maxX+1;d.y1=minY;d.y2=maxY+1;
        d.width=d.x2-d.x1;d.height=d.y2-d.y1;d.area=d.width*d.height;
        results.append(d);
    }
    std::stable_sort(results.begin(),results.end(),[](const Detection& a,const Detection& b){return a.confidence>b.confidence;});
    return results;
}

// 由 AA-CLIP 单窗口输出生成检测结果（有像素阈值时走融合定位，否则整窗一个框）
QVector<Detection> aaClipRegions(double score, const QVector<float>& heat,
    const PreprocessResult& b, const AaClipConfig& config, double threshold,
    const QHash<QString,int>& classIds) {
    validateWindow(b,heat,score);
    if(config.pixelThreshold) {
        AaClipHeatmapFusion fusion(QSize(b.origWidth,b.origHeight));
        fusion.add(QRect(0,0,b.origWidth,b.origHeight),b,heat,score);
        return fusion.regions(config,threshold,classIds);
    }
    if(threshold<0)threshold=config.imageThreshold;
    thresholdValue(QJsonValue(threshold),"image_threshold");
    if(score<threshold)return {};
    Detection d;
    d.className=config.className();d.labelId=1;d.classId=classIds.value(d.className,1);
    d.confidence=score;d.x2=b.origWidth;d.y2=b.origHeight;
    d.width=d.x2;d.height=d.y2;d.area=d.width*d.height;
    return {d};
}
}
