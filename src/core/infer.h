// AA-CLIP and Faster R-CNN ONNX inference.
// Returned regions use original image coordinates; uncalibrated maps yield window bounds.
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

/// 一个检测结果，坐标已在**原图坐标系**。
struct Detection {
    /// 1-based 类别 ID（对应 defect_class.class_id）。
    int classId = 0;
    /// 模型类别名。
    QString className;
    /// AA-CLIP 异常类别固定为 1，用于叠加框颜色。
    int labelId = 0;
    double confidence = 0.0;
    /// (x_min, y_min, x_max, y_max)，原图像素。
    double x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0;
    double width = 0.0;
    double height = 0.0;
    double area = 0.0;
    double inferenceMs = 0.0;
    int weldIndex = 0; // 1-based within this image, 0 for pre-cropped input

    /// 按 labelId 取画框颜色（与 Web 端 DEFECT_COLORS 同一套色，
    /// 按类别下标轮转而不是按类别名 —— 后端加类别时不用补色板）。
    ///
    /// 色板在 core 内自带一份：core 不能反向依赖 ui/ 层。
    /// ui/infer_palette.h 里的 colorForLabel() 用的是同一组色值。
    QString color() const;
};

/// 推理或模型验证失败；通过 std::exception 转为 GUI/CLI 可读错误。
class InferError : public std::exception {
public:
    explicit InferError(QString message)
        : message_(std::move(message)), what_(message_.toStdString()) {}
    const QString& message() const { return message_; }
    const char* what() const noexcept override { return what_.c_str(); }

private:
    QString message_;
    std::string what_;  ///< what() 必须返回稳定指针，所以不能现场转换。
};

/// 包一层 Ort::Session。
class OnnxDetector {
public:
    /// 从同名 JSON 或 metadata.json 读取模型配置。
    explicit OnnxDetector(const QString& onnxPath);

    ~OnnxDetector();
    OnnxDetector(const OnnxDetector&) = delete;
    OnnxDetector& operator=(const OnnxDetector&) = delete;

    /// 单个已标准化窗口的推理。threshold<0 使用元数据中的图像阈值。
    ///
    /// classIdMap 是「类别名 -> 1-based class_id」；缺失的名字退化成
    /// labelId，保证不丢检测。
    QVector<Detection> detect(const PreprocessResult& batch, double confThreshold = -1.0,
                              const QHash<QString, int>& classIdMap = QHash<QString, int>()) const;

    /// 完整焊缝图像入口：亮度标准化、切片、CLIP 预处理、原图坐标回映。
    QVector<Detection> detect(const QImage& image, double threshold = -1.0,
        const QHash<QString,int>& classIdMap = {}) const;
    double imageThreshold() const;
    QString modelDescription() const;

    QStringList classNames() const { return classNames_; }
    QString onnxPath() const { return onnxPath_; }

    /// 实际生效的 EP（CPU / CUDA …），检测日志里要能看出这台机器用的是什么。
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

/// 建 ORT session：CUDA > CPU（预留 DML），log_severity_level = 3。
///
/// 返回 provider 列表（按优先级），供日志/自检使用。
QStringList createSession(const QString& onnxPath, int intraOpThreads = 0);

/// 当前 ORT 库编译时**可用**的 provider（不等于本次 session 实际用的）。
QStringList availableProviders();

/// ORT 版本字符串。
QString onnxRuntimeVersion();

}  // namespace weld
