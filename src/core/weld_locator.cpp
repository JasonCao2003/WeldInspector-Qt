#include "core/weld_locator.h"
#include "core/aaclip.h"
#include <QJsonArray>
#include <QPolygonF>
#include <onnxruntime_cxx_api.h>
#include <algorithm>
#include <cmath>
#include <limits>

namespace weld {
namespace {
struct Letterbox {
    double scale;
    int w, h, left, top;
    Letterbox(QSize size, int side) {
        scale = double(side) / std::max(size.width(), size.height());
        w = std::max(1, int(std::nearbyint(size.width()*scale)));
        h = std::max(1, int(std::nearbyint(size.height()*scale)));
        left = (side-w)/2;
        top = (side-h)/2;
    }
};

struct Box {
    double x,y,w,h,score,angle;
    struct Cov { double a,b,c,det; };
    Cov covariance() const {
        const double u=w*w/12, v=h*h/12, s=std::sin(angle), t=std::cos(angle);
        return {u*t*t+v*s*s, u*s*s+v*t*t, (u-v)*s*t, u*v};
    }
    // Probabilistic IoU for rotated boxes, as used by the Web detector.
    double overlap(const Box& other) const {
        const auto p=covariance(), q=other.covariance();
        const double a=p.a+q.a, b=p.b+q.b, c=p.c+q.c, dx=x-other.x, dy=y-other.y;
        const double det=a*b-c*c, eps=1e-7;
        const double d=(a*dy*dy+b*dx*dx-2*c*dx*dy)/(4*(det+eps))
                       + .5*std::log(det/(4*std::sqrt(p.det*q.det)+eps)+eps);
        return 1-std::sqrt(1-std::exp(-std::clamp(d,eps,100.))+eps);
    }
};

double polygonArea(const QPolygonF& points) {
    double sum=0;
    for(int i=0;i<4;++i) {
        const auto a=points[i], b=points[(i+1)%4];
        sum+=a.x()*b.y()-a.y()*b.x();
    }
    return std::abs(sum)*.5;
}

QPointF clipped(QPointF p,QSize size) {
    return {std::clamp(p.x(),0.,double(size.width()-1)),
            std::clamp(p.y(),0.,double(size.height()-1))};
}

double cubic(double x) {
    x=std::abs(x);
    return x<=1 ? (1.25*x-2.25)*x*x+1 : ((-.75*x+3.75)*x-6)*x+3;
}
}

QVector<WeldRegion> decodeWelds(const float* data,int n,QSize size,int side,double conf,double iou) {
    const Letterbox pad(size,side);
    QVector<Box> candidates, kept;
    for(int i=0;i<n;++i) {
        for(int j=0;j<6;++j)
            if(!std::isfinite(data[j*n+i])) throw InferError(QStringLiteral("焊缝定位输出含无效数值"));
        Box box{data[i],data[n+i],data[2*n+i],data[3*n+i],data[4*n+i],data[5*n+i]};
        if(box.score>=conf && box.w>=1 && box.h>=1) candidates.append(box);
    }
    std::stable_sort(candidates.begin(),candidates.end(),[](const Box& a,const Box& b){return a.score>b.score;});
    QVector<WeldRegion> regions;
    for(const Box& box:candidates) {
        if(std::any_of(kept.begin(),kept.end(),[&](const Box& k){return k.overlap(box)>iou;})) continue;
        kept.append(box);
        const QPointF center((box.x-pad.left)/pad.scale,(box.y-pad.top)/pad.scale);
        const double c=std::cos(box.angle), s=std::sin(box.angle);
        const QPointF u=QPointF(c,s)*(box.w/(2*pad.scale)), v=QPointF(-s,c)*(box.h/(2*pad.scale));
        QPolygonF quad{center-u-v,center+u-v,center+u+v,center-u+v};
        for(auto& p:quad) p=clipped(p,size);
        if(polygonArea(quad)<16) continue;
        // Align the upper long edge left-to-right before rectification.
        auto length=[&](int i){return QLineF(quad[i],quad[(i+1)%4]).length();};
        int first=std::max(length(0),length(2))>=std::max(length(1),length(3)) ? 0 : 1;
        if(quad[first].y()+quad[first+1].y()>quad[first+2].y()+quad[(first+3)%4].y()) first+=2;
        std::rotate(quad.begin(),quad.begin()+first,quad.end());
        if(quad[1].x()<quad[0].x()) {std::swap(quad[0],quad[1]);std::swap(quad[2],quad[3]);}
        const int w=std::max(2,int(std::nearbyint(std::max(length(0),length(2)))));
        const int h=std::max(2,int(std::nearbyint(std::max(length(1),length(3)))));
        QPolygonF target{QPointF(0,0),QPointF(w-1,0),QPointF(w-1,h-1),QPointF(0,h-1)};
        QTransform inverse;
        if(QTransform::quadToQuad(target,quad,inverse) && inverse.isInvertible())
            regions.append(WeldRegion{QSize(w,h),inverse,box.score});
    }
    return regions;
}

QImage WeldRegion::crop(const QImage& gray) const {
    QImage result(size,QImage::Format_Grayscale8);
    if(result.isNull()) throw InferError(QStringLiteral("无法分配焊缝图像"));
    for(int y=0;y<size.height();++y) {
        auto* row=result.scanLine(y);
        for(int x=0;x<size.width();++x) {
            const auto p=clipped(toOriginal.map(QPointF(x,y)),gray.size());
            const int ix=int(p.x()), iy=int(p.y());
            double value=0;
            for(int j=iy-1;j<=iy+2;++j) {
                const auto* line=gray.constScanLine(std::clamp(j,0,gray.height()-1));
                double sum=0;
                for(int i=ix-1;i<=ix+2;++i)
                    sum+=line[std::clamp(i,0,gray.width()-1)]*cubic(i-p.x());
                value+=sum*cubic(j-p.y());
            }
            row[x]=uchar(std::clamp(std::lround(value),0L,255L));
        }
    }
    return result.convertToFormat(QImage::Format_RGB888);
}

bool WeldRegion::mapDetection(Detection& d,QSize bounds) const {
    QPolygonF polygon{{d.x1,d.y1},{d.x2,d.y1},{d.x2,d.y2},{d.x1,d.y2}};
    for(auto& p:polygon) p=clipped(toOriginal.map(p),bounds);
    const QRectF rect=polygon.boundingRect();
    d.x1=rect.left(); d.y1=rect.top(); d.x2=rect.right(); d.y2=rect.bottom();
    d.width=rect.width(); d.height=rect.height(); d.area=polygonArea(polygon);
    return d.area>0;
}

struct WeldLocator::Impl {
    Ort::Env env{ORT_LOGGING_LEVEL_ERROR,"weld_obb"};
    Ort::Session session{nullptr};
    int side, padding;
    double conf,iou;
};

WeldLocator::~WeldLocator()=default;
WeldLocator::WeldLocator(const QString& path):impl_(std::make_unique<Impl>()) {
    auto& m=*impl_;
    const auto meta=readModelMetadata(path);
    m.side=meta["imgsz"].toInt();
    m.padding=meta["padding_value"].toInt(-1);
    m.conf=meta["conf_threshold"].toDouble(-1);
    m.iou=meta["iou_threshold"].toDouble(-1);
    if(meta["model_type"]!="yolo_obb" || meta["task"]!="obb" ||
       meta["class_names"].toArray()!=QJsonArray{"weld"} ||
       m.side<2 || m.side>4096 || m.padding<0 || m.padding>255 ||
       m.conf<0 || m.conf>1 || m.iou<0 || m.iou>1)
        throw InferError(QStringLiteral("焊缝定位模型配置无效，请检查 weld_obb.json"));
    Ort::SessionOptions options;
    options.SetIntraOpNumThreads(4);
#ifdef _WIN32
    m.session=Ort::Session(m.env,path.toStdWString().c_str(),options);
#else
    m.session=Ort::Session(m.env,path.toUtf8().constData(),options);
#endif
    auto& session=m.session;
    Ort::AllocatorWithDefaultOptions allocator;
    if(session.GetInputCount()!=1 || session.GetOutputCount()!=1 ||
       std::string(session.GetInputNameAllocated(0,allocator).get())!="images" ||
       std::string(session.GetOutputNameAllocated(0,allocator).get())!="output0")
        throw InferError(QStringLiteral("焊缝定位模型需要 images 和 output0"));
    auto in=session.GetInputTypeInfo(0),out=session.GetOutputTypeInfo(0);
    auto input=in.GetTensorTypeAndShapeInfo(),output=out.GetTensorTypeAndShapeInfo();
    const auto shape=output.GetShape();
    if(input.GetElementType()!=ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT ||
       input.GetShape()!=std::vector<int64_t>{1,3,m.side,m.side} ||
       output.GetElementType()!=ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT ||
       shape.size()!=3 || shape[0]!=1 || shape[1]!=6)
        throw InferError(QStringLiteral("焊缝定位模型输入或输出形状错误"));
}

QVector<Detection> WeldLocator::detect(const QImage& image,const OnnxDetector& detector,
        double threshold,const QHash<QString,int>& classes,int* weldCount) const {
    if(image.isNull()) throw InferError(QStringLiteral("焊缝定位需要有效图像"));
    const auto gray=image.convertToFormat(QImage::Format_Grayscale8);
    auto& m=*impl_;
    const Letterbox pad(gray.size(),m.side);
    const int plane=m.side*m.side;
    std::vector<float> pixels(3*plane,m.padding/255.f);
    // Bilinear resize with half-pixel centers and replicated borders.
    for(int y=0;y<pad.h;++y) {
        const double v=std::max(0.,(y+.5)*gray.height()/pad.h-.5);
        const int iy=int(v);
        const auto* a=gray.constScanLine(iy);
        const auto* b=gray.constScanLine(std::min(iy+1,gray.height()-1));
        for(int x=0;x<pad.w;++x) {
            const double u=std::max(0.,(x+.5)*gray.width()/pad.w-.5);
            const int ix=int(u), next=std::min(ix+1,gray.width()-1);
            const double top=a[ix]+(a[next]-a[ix])*(u-ix);
            const double bottom=b[ix]+(b[next]-b[ix])*(u-ix);
            pixels[(y+pad.top)*m.side+x+pad.left]=std::round(top+(bottom-top)*(v-iy))/255.f;
        }
    }
    for(int i=1;i<3;++i) std::copy_n(pixels.begin(),plane,pixels.begin()+i*plane);
    auto mem=Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,OrtMemTypeDefault);
    const int64_t shape[]={1,3,m.side,m.side};
    auto input=Ort::Value::CreateTensor<float>(mem,pixels.data(),pixels.size(),shape,4);
    const char* in="images";
    const char* out="output0";
    auto result=m.session.Run(Ort::RunOptions{nullptr},&in,&input,1,&out,1);
    const auto dims=result[0].GetTensorTypeAndShapeInfo().GetShape();
    if(dims.size()!=3 || dims[0]!=1 || dims[1]!=6 || dims[2]>std::numeric_limits<int>::max()/6)
        throw InferError(QStringLiteral("焊缝定位结果格式错误"));
    const auto regions=decodeWelds(result[0].GetTensorData<float>(),int(dims[2]),gray.size(),m.side,m.conf,m.iou);
    if(weldCount) *weldCount=int(regions.size());
    if(regions.isEmpty()) throw InferError(QStringLiteral("未定位到焊缝，未执行缺陷检测，请人工复核"));
    QVector<Detection> detections;
    int index=0;
    for(const auto& region:regions) {
        ++index;
        auto local=detector.detect(region.crop(gray),threshold,classes);
        for(auto& defect:local) {
            defect.weldIndex=index;
            if(region.mapDetection(defect,gray.size())) detections.append(defect);
        }
    }
    return detections;
}
}
