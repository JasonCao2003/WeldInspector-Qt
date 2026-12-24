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


// PIL 的三角（bilinear）滤波核
double pilBilinearFilter(double x) {
    if (x < 0.0) x = -x;
    if (x < 1.0) return 1.0 - x;
    return 0.0;
}

double pilBicubicFilter(double x) {
    x=std::abs(x);
    if(x<1.) return ((1.5*x-2.5)*x)*x+1.;
    if(x<2.) return (((x-5.)*x+8.)*x-4.)*-.5;
    return 0.;
}

struct ResampleCoeffs {
    std::vector<int> bounds;
    std::vector<double> weights;
    int kSize = 0;
};

ResampleCoeffs precomputeResampleCoeffs(int inSize, int outSize, bool bicubic = false) {
    ResampleCoeffs result;
    const double scale = double(inSize) / double(outSize);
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
            constexpr double precision=4194304.;
            for(int x=0;x<xMax;++x)
                k[x]=double(int(k[x]*precision+(k[x]<0 ? -.5 : .5)))/precision;
        }
        result.bounds[size_t(xx) * 2] = xMin;
        result.bounds[size_t(xx) * 2 + 1] = xMin + xMax;
    }
    return result;
}

// 取整 + 截断到 8bit
int clipRound8(double value) {
    const double rounded = std::floor(value + 0.5);
    if (rounded <= 0.0) return 0;
    if (rounded >= 255.0) return 255;
    return int(rounded);
}

}

QSize DetectorPreprocess::targetSize(int height, int width, int minSize, int maxSize) {
    if (height <= 0 || width <= 0) return {1, 1};
    const double shortest = std::min(height, width);
    const double longest = std::max(height, width);
    const double scale = std::min(minSize / shortest, maxSize / longest);
    const int newH = std::max(int(std::floor(height * scale)), 1);
    const int newW = std::max(int(std::floor(width * scale)), 1);
    return {newW, newH};
}

static QImage resizeLikePil(const QImage& source, int targetWidth, int targetHeight, bool bicubic) {
    if (source.isNull() || targetWidth <= 0 || targetHeight <= 0) return {};

    const int srcW = source.width();
    const int srcH = source.height();
    if (srcW == targetWidth && srcH == targetHeight) {
        return source.convertToFormat(QImage::Format_RGB888);
    }

    const QImage src = source.convertToFormat(QImage::Format_RGB888);
    const uchar* srcBits = src.constBits();
    const int srcStride = src.bytesPerLine();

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

    const QImage resized = resizeLikePilBilinear(rgb, result.imgW, result.imgH);

    result.canvasH = roundUp(result.imgH, sizeDivisible_);
    result.canvasW = roundUp(result.imgW, sizeDivisible_);

    const size_t floats =
        size_t(3) * size_t(result.canvasH) * size_t(result.canvasW);
    result.tensorBytes = int(floats * sizeof(float));

    QByteArray buffer(int(floats * sizeof(float)), '\0');
    float* tensor = reinterpret_cast<float*>(buffer.data());

    const int stride = resized.bytesPerLine();
    const uchar* bits = resized.constBits();
    for (int y = 0; y < result.imgH; ++y) {
        const uchar* row = bits + y * stride;
        for (int x = 0; x < result.imgW; ++x) {
            const uchar* pixel = row + x * 3;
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

}
