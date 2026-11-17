#include "core/preprocess.h"

#include <QtMath>

#include <cmath>
#include <cstring>
#include <vector>

namespace weld {
namespace {

int roundUp(int value, int multiple) {
    if (multiple <= 0) return value;
    return int(std::ceil(double(value) / multiple) * multiple);
}

// ---------------------------------------------------------------------------
// PIL `Image.BILINEAR` 的等价实现（复刻 Pillow Resample.c）
// ---------------------------------------------------------------------------
//
// ⚠️⚠️ **这里曾经有一个真实的数值 bug，已修。原因值得写下来：**
//
// 旧实现是「朴素 2x2 双线性 + 半像素对齐」，注释里声称它等价于
//   `torchvision interpolate(mode='bilinear', align_corners=False, antialias=False)`。
// 但 Python 版**根本没用 torchvision** —— preprocess.py 里是
//   `rgb.resize((img_w, img_h), resample=Image.BILINEAR)`。
//
// 而 PIL 的 `Image.resize` 在**降采样**时会把滤波核按缩放比展宽
// （support = 1.0 * filterscale，ksize = ceil(support)*2+1）。4809→1024
// 这种 4.7 倍降采样下，ksize = 11，做的是面积加权的抗混叠重采样；
// 朴素 2x2 只平均 4 个点，根本不是同一个滤波器。
//
// 实测张量 max-abs-diff = 0.211765（≈54/255，PRD 容差是 2/255），
// 检测框最大坐标偏差 428px、置信度偏差 0.329 —— 推理结果整体漂移。
//
// 结论：**推理输入的缩放语义由 Python 侧的 PIL 决定**，不是由
// torchvision 的文档决定的。凡是「数值必须与 Python 版一致」的地方，
// 都要以 Python 版**实际调用的库**为准，不要照抄框架文档。

/// PIL 的三角（bilinear）滤波核。BILINEAR 的 filter.support = 1.0。
double pilBilinearFilter(double x) {
    if (x < 0.0) x = -x;
    if (x < 1.0) return 1.0 - x;
    return 0.0;
}

double pilBicubicFilter(double x) {
    x=std::abs(x);
    // Pillow BICUBIC: Catmull-Rom (a=-0.5), with antialiasing on downsampling.
    if(x<1.) return ((1.5*x-2.5)*x)*x+1.;
    if(x<2.) return (((x-5.)*x+8.)*x-4.)*-.5;
    return 0.;
}

/// 复刻 Pillow Resample.c 的 `precompute_coeffs`（filter.support = 1.0）。
struct ResampleCoeffs {
    std::vector<int> bounds;      ///< 每个输出样本的 [begin, end) 源索引区间
    std::vector<double> weights;  ///< outSize * kSize，已归一化
    int kSize = 0;
};

ResampleCoeffs precomputeResampleCoeffs(int inSize, int outSize, bool bicubic = false) {
    ResampleCoeffs result;
    const double scale = double(inSize) / double(outSize);
    // filterscale = max(scale, 1.0)：放大时仍是 1.0，缩小时按缩放比展宽。
    double filterScale = scale;
    if (filterScale < 1.0) filterScale = 1.0;
    const double support = (bicubic ? 2.0 : 1.0) * filterScale;
    result.kSize = int(std::ceil(support)) * 2 + 1;

    result.bounds.resize(size_t(outSize) * 2);
    result.weights.assign(size_t(outSize) * size_t(result.kSize), 0.0);

    const double invFilterScale = 1.0 / filterScale;
    for (int xx = 0; xx < outSize; ++xx) {
        const double center = (xx + 0.5) * scale;
        int xMin = int(center - support + 0.5);
        if (xMin < 0) xMin = 0;
        int xMax = int(center + support + 0.5);
        if (xMax > inSize) xMax = inSize;
        xMax -= xMin;

        double* k = &result.weights[size_t(xx) * size_t(result.kSize)];
        double sum = 0.0;
        for (int x = 0; x < xMax; ++x) {
            const double position=(x+xMin-center+0.5)*invFilterScale;
            k[x] = bicubic ? pilBicubicFilter(position) : pilBilinearFilter(position);
            sum += k[x];
        }
        if (sum != 0.0) {
            for (int x = 0; x < xMax; ++x) k[x] /= sum;
        }
        if (bicubic) {
            // Pillow Resample.c normalizes 8-bit coefficients to signed 22-bit
            // fixed point before each pass. Binary fractions remain exact here.
            // https://github.com/python-pillow/Pillow/blob/main/src/libImaging/Resample.c
            constexpr double precision=4194304.;
            for(int x=0;x<xMax;++x)
                k[x]=double(int(k[x]*precision+(k[x]<0 ? -.5 : .5)))/precision;
        }
        // ⚠️ 存的是**绝对**区间 [xMin, xMin+count)，不是 [xMin, count)。
        //    PIL 内部那个减法只是它自己的局部变量写法；这里若照抄成
        //    「个数」，下面按 `i = begin; i < end` 循环就会从 xMin 少读
        //    若干个像素 —— 实测表现为高亮边缘整列塌向 0。
        result.bounds[size_t(xx) * 2] = xMin;
        result.bounds[size_t(xx) * 2 + 1] = xMin + xMax;
    }
    return result;
}

/// 取整 + 截断到 8bit。PIL 每趟 pass 结束都会落回 uint8，
/// 所以**两趟之间**也要取整 —— 只在最后取整会差 ±1 LSB。
int clipRound8(double value) {
    const double rounded = std::floor(value + 0.5);
    if (rounded <= 0.0) return 0;
    if (rounded >= 255.0) return 255;
    return int(rounded);
}

}  // namespace

QSize DetectorPreprocess::targetSize(int height, int width, int minSize, int maxSize) {
    if (height <= 0 || width <= 0) return {1, 1};
    const double shortest = std::min(height, width);
    const double longest = std::max(height, width);
    const double scale = std::min(minSize / shortest, maxSize / longest);
    const int newH = std::max(int(std::floor(height * scale)), 1);
    const int newW = std::max(int(std::floor(width * scale)), 1);
    // ⚠️ QSize 的构造顺序是 (width, height) —— 这里**必须**按 (newW, newH) 返回。
    //    写成 {newH, newW} 会让非方形影像的缩放长宽互换：推理输入被转置，
    //    而 RPN 的 valid_mask 与坐标回缩仍按未转置的尺寸算，结果必然错。
    return {newW, newH};
}

static QImage resizeLikePil(const QImage& source, int targetWidth, int targetHeight, bool bicubic) {
    if (source.isNull() || targetWidth <= 0 || targetHeight <= 0) return {};

    const int srcW = source.width();
    const int srcH = source.height();
    if (srcW == targetWidth && srcH == targetHeight) {
        return source.convertToFormat(QImage::Format_RGB888);
    }

    // 统一转到 RGB888，后面按字节取样，通道序即 R,G,B。
    const QImage src = source.convertToFormat(QImage::Format_RGB888);
    const uchar* srcBits = src.constBits();
    const int srcStride = src.bytesPerLine();

    // --- 第一趟：水平（与 PIL 一致，先横后竖）---
    int midW = srcW;
    std::vector<uchar> mid;
    if (srcW != targetWidth) {
        const ResampleCoeffs coeffs = precomputeResampleCoeffs(srcW, targetWidth, bicubic);
        mid.resize(size_t(targetWidth) * size_t(srcH) * 3);
        midW = targetWidth;
        for (int y = 0; y < srcH; ++y) {
            const uchar* row = srcBits + size_t(y) * size_t(srcStride);
            for (int x = 0; x < targetWidth; ++x) {
                const int begin = coeffs.bounds[size_t(x) * 2];
                const int end = coeffs.bounds[size_t(x) * 2 + 1];
                const double* k = &coeffs.weights[size_t(x) * size_t(coeffs.kSize)];
                uchar* out = &mid[(size_t(y) * size_t(targetWidth) + size_t(x)) * 3];
                for (int channel = 0; channel < 3; ++channel) {
                    double acc = 0.0;
                    for (int i = begin; i < end; ++i) {
                        acc += k[i - begin] * double(row[size_t(i) * 3 + channel]);
                    }
                    out[channel] = uchar(clipRound8(acc));
                }
            }
        }
    } else {
        mid.resize(size_t(srcW) * size_t(srcH) * 3);
        for (int y = 0; y < srcH; ++y) {
            std::memcpy(&mid[size_t(y) * size_t(srcW) * 3],
                        srcBits + size_t(y) * size_t(srcStride), size_t(srcW) * 3);
        }
    }

    // --- 第二趟：垂直 ---
    QImage out(targetWidth, targetHeight, QImage::Format_RGB888);
    uchar* dstBits = out.bits();
    const int dstStride = out.bytesPerLine();

    if (srcH != targetHeight) {
        const ResampleCoeffs coeffs = precomputeResampleCoeffs(srcH, targetHeight, bicubic);
        for (int y = 0; y < targetHeight; ++y) {
            const int begin = coeffs.bounds[size_t(y) * 2];
            const int end = coeffs.bounds[size_t(y) * 2 + 1];
            const double* k = &coeffs.weights[size_t(y) * size_t(coeffs.kSize)];
            uchar* dstRow = dstBits + size_t(y) * size_t(dstStride);
            for (int x = 0; x < targetWidth; ++x) {
                uchar* pixel = dstRow + size_t(x) * 3;
                for (int channel = 0; channel < 3; ++channel) {
                    double acc = 0.0;
                    for (int i = begin; i < end; ++i) {
                        acc += k[i - begin] *
                               double(mid[(size_t(i) * size_t(midW) + size_t(x)) * 3 + channel]);
                    }
                    pixel[channel] = uchar(clipRound8(acc));
                }
            }
        }
    } else {
        for (int y = 0; y < targetHeight; ++y) {
            std::memcpy(dstBits + size_t(y) * size_t(dstStride),
                        &mid[size_t(y) * size_t(midW) * 3], size_t(midW) * 3);
        }
    }
    return out;
}

QImage resizeLikePilBilinear(const QImage& source, int width, int height) {
    return resizeLikePil(source,width,height,false);
}

QImage resizeLikePilBicubic(const QImage& source, int width, int height) {
    return resizeLikePil(source,width,height,true);
}

PreprocessResult DetectorPreprocess::process(const QImage& image) const {
    PreprocessResult result;
    const QImage rgb = image.convertToFormat(QImage::Format_RGB888);
    result.origWidth = rgb.width();
    result.origHeight = rgb.height();

    const QSize target = targetSize(result.origHeight, result.origWidth, minSize_, maxSize_);
    result.imgH = target.height();
    result.imgW = target.width();

    // PIL `Image.BILINEAR` 的等价实现。**降采样时 PIL 是做抗混叠的**
    //（核按缩放比展宽），不是朴素 2x2 —— 详见文件头与 resizeLikePilBilinear
    // 上方的说明。**绝不能换成 QImage::scaled 或 LANCZOS**，
    // 否则推理输入会变、检测结果会变。
    const QImage resized = resizeLikePilBilinear(rgb, result.imgW, result.imgH);

    result.canvasH = roundUp(result.imgH, sizeDivisible_);
    result.canvasW = roundUp(result.imgW, sizeDivisible_);

    const size_t floats =
        size_t(3) * size_t(result.canvasH) * size_t(result.canvasW);
    result.tensorBytes = int(floats * sizeof(float));

    // 一次性分配并清零：补零区域靠 zero-initialization 得到，
    // 避免再单独 copy 一遍 padded 张量。
    QByteArray buffer(int(floats * sizeof(float)), '\0');
    float* tensor = reinterpret_cast<float*>(buffer.data());

    const int stride = resized.bytesPerLine();
    const uchar* bits = resized.constBits();
    for (int y = 0; y < result.imgH; ++y) {
        const uchar* row = bits + y * stride;
        for (int x = 0; x < result.imgW; ++x) {
            const uchar* pixel = row + x * 3;
            // CHW 布局：R/G/B 三个平面各一张。
            tensor[size_t(y) * result.canvasW + x] = float(pixel[0]) / 255.0f;
            tensor[size_t(result.canvasH) * result.canvasW + size_t(y) * result.canvasW + x] =
                float(pixel[1]) / 255.0f;
            tensor[size_t(2) * result.canvasH * result.canvasW +
                   size_t(y) * result.canvasW + x] = float(pixel[2]) / 255.0f;
        }
    }

    result.images = buffer;
    return result;
}

QByteArray DetectorPreprocess::normalize(const QByteArray& images, int height, int width) {
    const size_t floats = size_t(3) * size_t(height) * size_t(width);
    if (images.size() < int(floats * sizeof(float))) return images;

    QByteArray out(int(floats * sizeof(float)), '\0');
    float* dst = reinterpret_cast<float*>(out.data());
    const float* src = reinterpret_cast<const float*>(images.constData());

    for (size_t c = 0; c < 3; ++c) {
        for (size_t i = 0; i < size_t(height) * size_t(width); ++i) {
            const size_t index = c * size_t(height) * size_t(width) + i;
            dst[index] = (src[index] - kImageMean[c]) / kImageStd[c];
        }
    }
    return out;
}

}  // namespace weld
