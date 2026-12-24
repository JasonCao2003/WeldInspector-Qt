#pragma once

#include <QByteArray>
#include <QImage>
#include <QSize>

namespace weld {

inline constexpr float kImageMean[3] = {0.485f, 0.456f, 0.406f};
inline constexpr float kImageStd[3] = {0.229f, 0.224f, 0.225f};

struct PreprocessResult {
    QByteArray images;
    int tensorBytes = 0;

    int imgH = 0;
    int imgW = 0;
    int canvasH = 0;
    int canvasW = 0;
    int origWidth = 0;
    int origHeight = 0;
    int padLeft = 0, padTop = 0;
    bool aaClip = false;

    // images 里第一个 float 的指针（喂 ORT 用）
    const float* data() const {
        return reinterpret_cast<const float*>(images.constData());
    }

    // 把 img_w 坐标系的 x 换算到原图坐标
    double scaleX() const { return imgW ? double(origWidth) / double(imgW) : 1.0; }
    // 把 img_h 坐标系的 y 换算到原图坐标
    double scaleY() const { return imgH ? double(origHeight) / double(imgH) : 1.0; }
};

class DetectorPreprocess {
public:
    DetectorPreprocess(int minSize = 640, int maxSize = 1024, int sizeDivisible = 32)
        : minSize_(minSize), maxSize_(maxSize), sizeDivisible_(sizeDivisible) {}

    // 按 min_size/max_size 算等比缩放后的 (h, w)
    static QSize targetSize(int height, int width, int minSize, int maxSize);

    // 执行「resize → 转张量 → 补零」
    PreprocessResult process(const QImage& image) const;

    // (x - mean) / std，正常推理不需要（ONNX 图内部已有这个 buffer）
    static QByteArray normalize(const QByteArray& images, int height, int width);

private:
    int minSize_;
    int maxSize_;
    int sizeDivisible_;
};

// PIL Image.BILINEAR 的等价实现（复刻 Pillow Resample.c）
QImage resizeLikePilBilinear(const QImage& source, int targetWidth, int targetHeight);
QImage resizeLikePilBicubic(const QImage& source, int targetWidth, int targetHeight);

}
