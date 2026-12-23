#pragma once

#include <QJsonObject>
#include <QRect>
#include <optional>
#include "core/infer.h"

namespace weld {

// A named sidecar takes precedence; metadata.json is supported for the exporter.
QJsonObject readModelMetadata(const QString& onnxPath);
bool copyModelMetadata(const QString& sourceOnnx, const QString& targetOnnx, QString* error);

struct AaClipConfig {
    double imageThreshold = 0;
    std::optional<double> pixelThreshold;
    bool tiled = true;
    bool percentileNormalize = false;
    static AaClipConfig fromJson(const QJsonObject& metadata);
    QString className() const;
};

struct ModelConfig {
    QStringList classes;
    std::optional<AaClipConfig> clip;
    double threshold() const { return clip ? clip->imageThreshold : 0.5; }
    static ModelConfig fromJson(const QJsonObject& metadata);
};

QVector<QRect> aaClipTiles(QSize size, bool tiled);
QImage normalizeAaClipImage(const QImage& image);
PreprocessResult preprocessAaClip(const QImage& image);

// Remap unpadded float heatmaps to native tile pixels, then average all overlapping
// windows before thresholding. Low image-score windows also contribute coverage.
class AaClipHeatmapFusion {
public:
    explicit AaClipHeatmapFusion(QSize imageSize);
    void add(const QRect& tile, const PreprocessResult& batch,
             const QVector<float>& heatmap, double imageScore);
    QVector<float> averaged() const;
    QVector<Detection> regions(const AaClipConfig& config, double imageThreshold,
                              const QHash<QString,int>& classIds) const;
private:
    QSize size_;
    QVector<float> sums_;
    QVector<quint16> coverage_;
    double imageScore_ = -1.;
};

QVector<Detection> aaClipRegions(double score, const QVector<float>& heatmap,
    const PreprocessResult& batch, const AaClipConfig& config, double threshold,
    const QHash<QString,int>& classIdMap);

} // namespace weld
