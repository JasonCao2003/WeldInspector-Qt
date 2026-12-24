#include "dr/io/ImageExporter.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageWriter>
#include <QPainter>
#include <QPen>

#include <algorithm>

namespace weld::dr::io {
namespace {

constexpr const char* kBoxColor = "#FF4D4F";
constexpr const char* kSelectedColor = "#FFD666";
constexpr const char* kLabelBg = "#B0000000";

struct FormatEntry {
    ExportFormat format;
    const char* suffix;
    const char* writerKey;
    bool supports16Bit;
};

const FormatEntry kFormats[] = {
    {ExportFormat::kPng, "png", "png", true},
    {ExportFormat::kJpeg, "jpg", "jpeg", false},
    {ExportFormat::kBmp, "bmp", "bmp", false},
    {ExportFormat::kTiff, "tiff", "tiff", true},
};

const FormatEntry& entryOf(ExportFormat format) {
    for (const FormatEntry& entry : kFormats) {
        if (entry.format == format) return entry;
    }
    return kFormats[0];
}

}

bool exportFormatFromExtension(const QString& extension, ExportFormat* outFormat) {
    if (outFormat == nullptr) return false;
    QString normalized = extension.trimmed().toLower();
    if (normalized.startsWith(QLatin1Char('.'))) normalized.remove(0, 1);

    for (const FormatEntry& entry : kFormats) {
        if (normalized == QLatin1String(entry.suffix)) {
            *outFormat = entry.format;
            return true;
        }
    }
    if (normalized == QLatin1String("jpeg")) {
        *outFormat = ExportFormat::kJpeg;
        return true;
    }
    if (normalized == QLatin1String("tif")) {
        *outFormat = ExportFormat::kTiff;
        return true;
    }
    return false;
}

QString exportFormatSuffix(ExportFormat format) {
    return QString::fromLatin1(entryOf(format).suffix);
}

QString exportImageFileName(const QString& basePath, ExportFormat format) {
    QString stem = QFileInfo(basePath).completeBaseName();
    if (stem.isEmpty()) stem = QStringLiteral("review");
    return QStringLiteral("%1.%2").arg(stem, exportFormatSuffix(format));
}

QString exportFormatWriterKey(ExportFormat format) {
    return QString::fromLatin1(entryOf(format).writerKey);
}


QImage renderDisplayImage(const ImageData& image, const WindowLevelLut& lut,
                          const QVector<DefectOverlay>& overlays, bool burnOverlays,
                          int selectedIndex, bool burnText) {
    QImage rendered = lut.apply(image);
    if (rendered.isNull()) return {};
    if (!burnOverlays || overlays.isEmpty()) return rendered;

    const double scale = std::max(1.0, std::min(4.0, rendered.width() / 1024.0));
    const double lineWidth = std::max(1.0, 2.0 * scale);

    QPainter painter(&rendered);
    painter.setRenderHint(QPainter::Antialiasing, true);

    QFont font = painter.font();
    font.setPixelSize(std::max(9.0, 11.0 * scale));
    painter.setFont(font);
    const QFontMetrics metrics(font);

    for (int index = 0; index < overlays.size(); ++index) {
        const DefectOverlay& overlay = overlays.at(index);
        const QRectF rect = overlay.rect();
        if (rect.isEmpty()) continue;

        const bool selected = (index == selectedIndex) || overlay.selected;
        QPen pen(QColor(selected ? kSelectedColor : kBoxColor), lineWidth);
        if (overlay.deleted) pen.setStyle(Qt::DashLine);
        pen.setCosmetic(true);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect.adjusted(lineWidth / 2, lineWidth / 2, -lineWidth / 2,
                                       -lineWidth / 2));

        if (!burnText || overlay.label.isEmpty()) continue;

        const QRect textRect = metrics.boundingRect(overlay.label)
                                   .adjusted(3 * scale, 1 * scale, -3 * scale, -1 * scale);
        const double textTop = rect.top() - textRect.height() - lineWidth;
        const double finalTop = textTop < 0.0 ? rect.top() + lineWidth : textTop;

        double finalLeft = rect.left();
        if (finalLeft + textRect.width() > rendered.width()) {
            finalLeft = std::max(0.0, double(rendered.width()) - textRect.width());
        }

        painter.fillRect(QRectF(finalLeft, finalTop, textRect.width(), textRect.height()),
                         QColor(kLabelBg));
        painter.setPen(QColor(kSelectedColor));
        painter.drawText(QRectF(finalLeft, finalTop, textRect.width(), textRect.height()),
                         Qt::AlignCenter, overlay.label);
    }
    painter.end();
    return rendered;
}

QImage renderGray16(const ImageData& image) {
    if (image.isNull()) return {};

    QImage out(image.width(), image.height(), QImage::Format_Grayscale16);
    for (int y = 0; y < image.height(); ++y) {
        const quint16* src = image.scanLine(y);
        if (src == nullptr) continue;
        std::copy(src, src + image.width(),
                  reinterpret_cast<quint16*>(out.scanLine(y)));
    }
    return out;
}


ExportResult exportImageAndJson(const QString& basePath, const ExportOptions& options,
                                 const QImage& renderedImage, const QString& labelmeJson) {
    ExportResult result;
    if (basePath.trimmed().isEmpty()) {
        result.error = QStringLiteral("导出路径为空");
        return result;
    }
    if (renderedImage.isNull()) {
        result.error = QStringLiteral("图像为空（解码失败或尚未加载原图）");
        return result;
    }

    QFileInfo info(basePath);
    QString stem = info.completeBaseName();
    if (stem.isEmpty()) stem = QStringLiteral("review");
    const QString directory = info.absolutePath();

    const QString imagePath =
        QDir(directory).filePath(exportImageFileName(basePath, options.format));
    const QString jsonPath = QDir(directory).filePath(
        QStringLiteral("%1.json").arg(stem));

    const QString tempPath = imagePath + QStringLiteral(".part");
    {
        QFile imageFile(tempPath);
        if (!imageFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            result.error =
                QStringLiteral("无法写入 %1：%2").arg(tempPath, imageFile.errorString());
            return result;
        }
        QImageWriter writer(&imageFile, exportFormatWriterKey(options.format).toLatin1());
        if (options.format == ExportFormat::kJpeg) {
            writer.setQuality(std::clamp(options.jpegQuality, 70, 100));
        }
        const bool written = writer.write(renderedImage);
        imageFile.close();
        if (!written || imageFile.error() != QFileDevice::NoError) {
            QFile::remove(tempPath);
            result.error = QStringLiteral("写入图片失败：%1").arg(writer.errorString());
            return result;
        }
    }
    if (QFileInfo::exists(imagePath) && !QFile::remove(imagePath)) {
        QFile::remove(tempPath);
        result.error = QStringLiteral("无法覆盖已存在的 %1（可能正被别的程序占用）")
                           .arg(imagePath);
        return result;
    }
    if (!QFile::rename(tempPath, imagePath)) {
        QFile::remove(tempPath);
        result.error = QStringLiteral("无法保存 %1（重命名失败）").arg(imagePath);
        return result;
    }

    const QByteArray jsonBytes = labelmeJson.toUtf8();
    const QString jsonTemp = jsonPath + QStringLiteral(".part");
    {
        QFile jsonFile(jsonTemp);
        if (!jsonFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            result.error =
                QStringLiteral("无法写入 %1：%2").arg(jsonTemp, jsonFile.errorString());
            return result;
        }
        const bool ok = jsonFile.write(jsonBytes) == jsonBytes.size();
        jsonFile.close();
        if (!ok || jsonFile.error() != QFileDevice::NoError) {
            QFile::remove(jsonTemp);
            result.error = QStringLiteral("写入 JSON 失败：%1").arg(jsonFile.errorString());
            return result;
        }
    }
    if (QFileInfo::exists(jsonPath)) QFile::remove(jsonPath);
    if (!QFile::rename(jsonTemp, jsonPath)) {
        QFile::remove(jsonTemp);
        result.error = QStringLiteral("无法保存 %1（重命名失败）").arg(jsonPath);
        return result;
    }

    result.ok = true;
    result.imagePath = imagePath;
    result.jsonPath = jsonPath;
    result.imageBytes = QFileInfo(imagePath).size();
    result.jsonBytes = jsonBytes.size();
    return result;
}

}