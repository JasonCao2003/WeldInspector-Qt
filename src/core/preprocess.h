// 推理前的图像预处理 —— ONNX 图的「图外那一半」。
//
// 对应 Python 版 weldinspector/core/preprocess.py，**逐位复刻**：
//   1. resize     —— 等比缩放到 min_size/max_size 约束内，用 PIL
//                    `Image.BILINEAR` 的口径（降采样时**带**抗混叠）。
//   2. batch      —— 补零到 size_divisible 的倍数。
//
// ⚠️ **不要用 QImage::scaled(..., SmoothTransformation)** 做推理输入：
//    它的滤波核与半像素对齐方式都和 PIL 的 BILINEAR 不同，会改变输入
//    分布、进而改变检测结果。下面 `resizeLikePilBilinear` 是按 Pillow
//    Resample.c 手写的等价实现。
//
// ⚠️ 补零后的画布尺寸 ≠ resize 后的真实尺寸。RPN 的 valid_mask 和
//    postprocess 的坐标回缩都用真实尺寸，所以 `img_h/img_w`（给 ONNX 的
//    尺寸输入）与 `canvas_h/canvas_w`（张量形状）必须分开存。
#pragma once

#include <QByteArray>
#include <QImage>
#include <QSize>

namespace weld {

/// 与 WeldInspector_py/app.py 保持一致的 ImageNet 归一化参数。
/// （归一化已内嵌在 ONNX 图内，这里仅供「与 PyTorch 结果对拍」用。）
inline constexpr float kImageMean[3] = {0.485f, 0.456f, 0.406f};
inline constexpr float kImageStd[3] = {0.229f, 0.224f, 0.225f};

/// 一次预处理的产物。
struct PreprocessResult {
    /// float32[1,3,canvas_h,canvas_w]，值域 [0,1]，RGB，**未归一化**。
    QByteArray images;
    /// tensor 字节数（images.size()）。
    int tensorBytes = 0;

    int imgH = 0;       ///< resize 后、补零前的真实高（喂给 ONNX 的 img_h）
    int imgW = 0;       ///< resize 后、补零前的真实宽
    int canvasH = 0;    ///< 补零后的画布高（= images 的 H）
    int canvasW = 0;    ///< 补零后的画布宽（= images 的 W）
    int origWidth = 0;
    int origHeight = 0;
    int padLeft = 0, padTop = 0;
    bool aaClip = false;

    /// images 里第一个 float 的指针（喂 ORT 用）。
    const float* data() const {
        return reinterpret_cast<const float*>(images.constData());
    }

    /// 把 img_w 坐标系的 x 换算到原图坐标。
    double scaleX() const { return imgW ? double(origWidth) / double(imgW) : 1.0; }
    /// 把 img_h 坐标系的 y 换算到原图坐标。
    double scaleY() const { return imgH ? double(origHeight) / double(imgH) : 1.0; }
};

/// 复刻 GeneralizedRCNNTransform 的 resize + batch_images。
class DetectorPreprocess {
public:
    DetectorPreprocess(int minSize = 640, int maxSize = 1024, int sizeDivisible = 32)
        : minSize_(minSize), maxSize_(maxSize), sizeDivisible_(sizeDivisible) {}

    /// 按 min_size/max_size 算等比缩放后的 (h, w)。
    ///
    /// 与 torchvision GeneralizedRCNNTransform.get_size 一致：
    /// 短边不小于 min_size，长边不超过 max_size，floor 取整。
    static QSize targetSize(int height, int width, int minSize, int maxSize);

    /// 执行「resize → 转张量 → 补零」。图像须为 8bit RGB。
    PreprocessResult process(const QImage& image) const;

    /// (x - mean) / std，正常推理不需要（ONNX 图内部已有这个 buffer），
    /// 给「拿 PyTorch 结果与 ONNX 结果比对」用。
    static QByteArray normalize(const QByteArray& images, int height, int width);

private:
    int minSize_;
    int maxSize_;
    int sizeDivisible_;
};

/// PIL `Image.BILINEAR` 的等价实现（复刻 Pillow Resample.c）。
///
/// 与 Python 版 preprocess.py 的 `rgb.resize(..., resample=Image.BILINEAR)`
/// 逐位对齐。⚠️ **降采样时 PIL 会做抗混叠**（滤波核按缩放比展宽），
/// 与朴素 2x2 双线性**不是同一个滤波器**，用错会让推理结果整体漂移
/// （实测张量 max-abs-diff 0.21、框偏差 428px）。
///
/// 与 PIL 原生输出最多差 1 LSB（PIL 内部用定点整数运算，这里用 double），
/// 远在 PRD 的 2/255 容差内。
QImage resizeLikePilBilinear(const QImage& source, int targetWidth, int targetHeight);
QImage resizeLikePilBicubic(const QImage& source, int targetWidth, int targetHeight);

}  // namespace weld
