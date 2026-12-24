#pragma once

#include <QImage>
#include <QString>
#include <QVector>

#include "dr/core/ImageData.h"
#include "dr/core/WindowLevelLut.h"
#include "dr/model/DefectOverlay.h"

namespace weld::dr::io {

enum class ExportFormat {
    kPng,
    kJpeg,
    kBmp,
    kTiff,
};

struct ExportOptions {
    ExportFormat format = ExportFormat::kPng;
    bool bitDepth16 = false;
    bool burnOverlays = true;
    bool burnText = true;
    int jpegQuality = 92;
};

struct ExportResult {
    bool ok = false;
    QString error;
    QString imagePath;
    QString jsonPath;
    qint64 imageBytes = 0;
    qint64 jsonBytes = 0;
};

// 扩展名 → 格式
bool exportFormatFromExtension(const QString& extension, ExportFormat* outFormat);

// 格式 → 规范扩展名（不含点）
QString exportFormatSuffix(ExportFormat format);

// 由「用户选定的基名 + 导出格式」推出实际写出的图片文件名（含扩展名
QString exportImageFileName(const QString& basePath, ExportFormat format);

// 格式 → Qt 的文件格式枚举字符串（供 QImageWriter 用）
QString exportFormatWriterKey(ExportFormat format);

// 渲染 8bit 显示图（16bit 经 LUT 映射）
QImage renderDisplayImage(const ImageData& image, const WindowLevelLut& lut,
                          const QVector<DefectOverlay>& overlays, bool burnOverlays,
                          int selectedIndex = -1, bool burnText = true);

// 渲染 16bit 灰度图（TIFF / PNG 归档用）
QImage renderGray16(const ImageData& image);

// 一次写出「图片 + 同名 JSON」
ExportResult exportImageAndJson(const QString& basePath, const ExportOptions& options,
                                 const QImage& renderedImage, const QString& labelmeJson);

}