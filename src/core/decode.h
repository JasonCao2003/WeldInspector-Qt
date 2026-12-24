#pragma once

#include <QByteArray>
#include <QImage>
#include <QJsonArray>
#include <QString>
#include <QVariantMap>
#include <exception>
#include <string>

namespace weld {

inline constexpr const char* kFormatDicom = "DICOM";
inline constexpr const char* kFormatTiff = "TIFF";
inline constexpr const char* kFormatBmp = "BMP";
inline constexpr const char* kFormatImage = "IMAGE";

// 需要「先转换、后展示」的格式
bool isSpecialFormat(const QString& fileType);

// 可导入的扩展名（仅用于文件对话框筛选；实际识别仍走魔数）
QStringList imageSuffixes();

class DecodeError : public std::exception {
public:
    explicit DecodeError(QString message)
        : message_(std::move(message)), what_(message_.toStdString()) {}
    const QString& message() const { return message_; }
    const char* what() const noexcept override { return what_.c_str(); }

private:
    QString message_;
    std::string what_;
};

struct ImageTag {
    QString name;
    QString label;
    QString value;
};

struct DecodedImage {
    QImage image;
    QString fileType;
    QVariantMap metadata;

    bool isSpecial() const { return isSpecialFormat(fileType); }
};

// 按魔数判定格式，不看扩展名
QString sniffFormat(const QByteArray& data);

// 把任意字节流解成一张 8bit RGB 图，并抽取可展示的元信息
DecodedImage decodeImage(const QByteArray& data, const QString& filename = {});

// 只探测尺寸（导入时用）
bool probeImageSize(const QByteArray& data, int* width, int* height);

}