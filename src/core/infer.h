#pragma once

#include <QHash>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QVector>
#include <exception>
#include <memory>
#include <string>

#include "core/preprocess.h"

namespace weld {

struct Detection {
    int classId = 0;
    QString className;
    int labelId = 0;
    double confidence = 0.0;
    double x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0;
    double width = 0.0;
    double height = 0.0;
    double area = 0.0;
    double inferenceMs = 0.0;
    int weldIndex = 0;

    // 按 labelId 取画框颜色（与 Web 端 DEFECT_COLORS 同一套色
    QString color() const;
};

class InferError : public std::exception {
public:
    explicit InferError(QString message)
        : message_(std::move(message)), what_(message_.toStdString()) {}
    const QString& message() const { return message_; }
    const char* what() const noexcept override { return what_.c_str(); }

private:
    QString message_;
    std::string what_;
};

class OnnxDetector {
public:
    // 从同名 JSON 或 metadata.json 读取模型配置
    explicit OnnxDetector(const QString& onnxPath);

    ~OnnxDetector();
    OnnxDetector(const OnnxDetector&) = delete;
    OnnxDetector& operator=(const OnnxDetector&) = delete;

    QVector<Detection> detect(const PreprocessResult& batch, double confThreshold = -1.0,
                              const QHash<QString, int>& classIdMap = QHash<QString, int>()) const;

    // 完整焊缝图像入口：亮度标准化、切片、CLIP 预处理、原图坐标回映
    QVector<Detection> detect(const QImage& image, double threshold = -1.0,
        const QHash<QString,int>& classIdMap = {}) const;
    double imageThreshold() const;
    QString modelDescription() const;

    QStringList classNames() const { return classNames_; }
    QString onnxPath() const { return onnxPath_; }

    // 实际生效的 EP（CPU / CUDA …），检测日志里要能看出这台机器用的是什么
    QString providers() const;

private:
    struct WindowPrediction;
    QVector<Detection> detectFaster(const PreprocessResult&, double, const QHash<QString,int>&) const;
    WindowPrediction predictWindow(const PreprocessResult& batch) const;
    struct Impl;
    std::unique_ptr<Impl> impl_;
    QString onnxPath_;
    QStringList classNames_;
};

// 建 ORT session：CUDA > CPU（预留 DML），log_severity_level = 3
QStringList createSession(const QString& onnxPath, int intraOpThreads = 0);

// 当前 ORT 库编译时可用的 provider（不等于本次 session 实际用的）
QStringList availableProviders();

// ORT 版本字符串
QString onnxRuntimeVersion();

}
