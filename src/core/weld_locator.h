#pragma once
#include "core/infer.h"
#include <QTransform>

namespace weld {
struct WeldRegion {
    QSize size;
    QTransform toOriginal;
    double score;
    QImage crop(const QImage& gray) const;
    bool mapDetection(Detection& defect, QSize bounds) const;
};

// Decode the single-class YOLO-OBB [6,N] output, including letterbox reversal.
QVector<WeldRegion> decodeWelds(const float* data, int count, QSize original,
                                 int side, double confidence, double iou);

class WeldLocator {
public:
    explicit WeldLocator(const QString& path);
    ~WeldLocator();
    QVector<Detection> detect(const QImage& image, const OnnxDetector& detector,
                              double threshold, const QHash<QString,int>& classes,
                              int* weldCount = nullptr) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
