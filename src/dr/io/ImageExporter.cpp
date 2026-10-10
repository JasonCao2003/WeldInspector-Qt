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

/// 缺陷框描边颜色。
///
/// 与画布上同一套（Theme::Canvas::kOverlay*）—— 留痕图和屏幕上看到的
/// 框必须是同一种红，否则复核员对不上「屏幕上框的是哪个」。
constexpr const char* kBoxColor = "#FF4D4F";
constexpr const char* kSelectedColor = "#FFD666";
constexpr const char* kLabelBg = "#B0000000";

/// 格式 → (扩展名, QImageWriter key)。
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

}  // namespace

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
    // jpeg / tif 是同一格式的常见别名，别让用户因为后缀写法不同而失败。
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

// -- 渲染 ---------------------------------------------------------------

QImage renderDisplayImage(const ImageData& image, const WindowLevelLut& lut,
                          const QVector<DefectOverlay>& overlays, bool burnOverlays,
                          int selectedIndex, bool burnText) {
    // ⚠️ 必须经 LUT。早先直接 `raw >> 8` 导出，出来的图与屏幕上看到的
    //    完全不同（丢掉全部窗宽窗位效果）—— 而用户是照着屏幕判读的，
    //    这等于交出一张与结论对不上的图。
    QImage rendered = lut.apply(image);
    if (rendered.isNull()) return {};
    if (!burnOverlays || overlays.isEmpty()) return rendered;

    // 框的描边宽度按图像尺寸缩放：4096px 的图上用 2px 细线几乎看不见，
    // 而 512px 的缩略图上用 8px 会把缺陷整个盖住。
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
        // 已删除的缺陷画虚线：留痕图要能看出「这一条当时是被删掉的」。
        if (overlay.deleted) pen.setStyle(Qt::DashLine);
        pen.setCosmetic(true);  ///< 不随图像缩放变粗
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect.adjusted(lineWidth / 2, lineWidth / 2, -lineWidth / 2,
                                       -lineWidth / 2));

        if (!burnText || overlay.label.isEmpty()) continue;

        // 标签画在框的上沿外侧；顶到图像上边界时改画到框内侧，
        // 否则一半标签会被裁掉（留痕图最常见的问题：缺陷框贴着图像上沿）。
        const QRect textRect = metrics.boundingRect(overlay.label)
                                   .adjusted(3 * scale, 1 * scale, -3 * scale, -1 * scale);
        const double textTop = rect.top() - textRect.height() - lineWidth;
        const double finalTop = textTop < 0.0 ? rect.top() + lineWidth : textTop;

        // 标签横向也不出图：靠右的缺陷标签会被右边界裁掉。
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

    // ⚠️ 逐行构造而不是先建 Format_Grayscale8 再转 —— 那样会经过 8bit
    //    中转，16bit 的高灰度区（焊缝附近）精度直接丢掉，归档件就废了。
    QImage out(image.width(), image.height(), QImage::Format_Grayscale16);
    for (int y = 0; y < image.height(); ++y) {
        const quint16* src = image.scanLine(y);
        if (src == nullptr) continue;
        // Format_Grayscale16 的一行是 width×2 字节，QImage 的行尾填充
        // 已由构造时按 4 字节对齐保证，不用手动清。
        std::copy(src, src + image.width(),
                  reinterpret_cast<quint16*>(out.scanLine(y)));
    }
    return out;
}

// -- 落盘 ---------------------------------------------------------------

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
    // 补扩展名：用户在文件对话框里可能没写后缀。**先剥掉已有后缀**，
    // 否则选「PNG 图片」但文件名写成 a.jpg 时会得到 a.jpg.png。
    QString stem = info.completeBaseName();
    if (stem.isEmpty()) stem = QStringLiteral("review");
    const QString directory = info.absolutePath();

    // ⚠️ 与 exportImageFileName 同一套命名：JSON 的 imagePath 由调用方按
    //    它写入，两处必须一致（否则 JSON 指向的图与实际写出的图对不上）。
    const QString imagePath =
        QDir(directory).filePath(exportImageFileName(basePath, options.format));
    const QString jsonPath = QDir(directory).filePath(
        QStringLiteral("%1.json").arg(stem));

    // ⚠️ 先写临时文件再改名：写到一半失败不会留下一个半张的图。
    //    留痕图是要归档的凭据，半张比没有更糟。
    //    （不用 QSaveFile：QImageWriter 拿不到 QSaveFile 的写入设备，
    //    只能退回 QFile + 手动 rename。）
    const QString tempPath = imagePath + QStringLiteral(".part");
    {
        QFile imageFile(tempPath);
        if (!imageFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            result.error =
                QStringLiteral("无法写入 %1：%2").arg(tempPath, imageFile.errorString());
            return result;
        }
        // QImageWriter 的第二个参数是 QByteArray（Qt 存的是 MIME 风格的
        // 格式名），传 QString 会匹配不上任何重载。
        QImageWriter writer(&imageFile, exportFormatWriterKey(options.format).toLatin1());
        if (options.format == ExportFormat::kJpeg) {
            writer.setQuality(std::clamp(options.jpegQuality, 70, 100));
        }
        const bool written = writer.write(renderedImage);
        imageFile.close();
        if (!written || imageFile.error() != QFileDevice::NoError) {
            QFile::remove(tempPath);  ///< 丢弃临时文件，不留半成品
            result.error = QStringLiteral("写入图片失败：%1").arg(writer.errorString());
            return result;
        }
    }
    // 目标已存在时先删：Qt 的 rename 在目标存在时行为随平台而异，
    // Windows 上 rename 到已存在的路径会直接失败。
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

    // 图片写成功才写 JSON。反过来的话会出现「有 JSON 没图」，
    // 回读时按 JSON 找不到对应底图。
    // 同样先写 .part 再改名，理由同上。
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

}  // namespace weld::dr::io