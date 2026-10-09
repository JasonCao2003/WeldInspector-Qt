// ONNX Runtime 推理封装 —— 对应 Python 版 weldinspector/core/infer.py。
//
// 对外只暴露 OnnxDetector::detect：输入 PreprocessResult，输出统一成
// 「原图坐标系的检测列表」—— 上层（评片页、复查页、任务队列）完全不需要
// 知道 ONNX 图的坐标系细节。
//
// ONNX 图契约（不可更改，见 PRD 附录 B）：
//   输入  images : float32 [1,3,H,W]  H/W 已是 32 的倍数，值域 [0,1]，RGB
//         img_h  : int64   []        resize 后（未补零）的高
//         img_w  : int64   []        resize 后（未补零）的宽
//   输出  boxes  : float32 [n,4]      xyxy，位于 (img_h,img_w) 坐标系
//         labels : int64   [n]        1-based
//         scores : float32 [n]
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
    /// ONNX 输出的原始 label（1-based，与 class_names 下标 +1 对应）。
    int labelId = 0;
    double confidence = 0.0;
    /// (x_min, y_min, x_max, y_max)，原图像素。
    double x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0;
    double width = 0.0;
    double height = 0.0;
    double area = 0.0;
    double inferenceMs = 0.0;

    /// 按 labelId 取画框颜色（与 Web 端 DEFECT_COLORS 同一套色，
    /// 按类别下标轮转而不是按类别名 —— 后端加类别时不用补色板）。
    ///
    /// 色板在 core 内自带一份：core 不能反向依赖 ui/ 层。
    /// ui/infer_palette.h 里的 colorForLabel() 用的是同一组色值。
    QString color() const;
};

/// 推理失败（模型加载失败 / 运行异常）。
///
/// ⚠️ **必须继承 `std::exception`**，理由同 `core::DecodeError`：
///    全工程 30 多处 `catch (const std::exception&)` 靠它把异常变成用户提示，
///    而本类早先是个「纯」类，一个都接不住。实测后果：ONNX 旁边缺
///    `*.json` 类别 sidecar 时，`--detect` 直接 SIGABRT（退出码 134），
///    `--output` 结果文件不写，日志只有一句「未捕获异常」。
///    真正的错因（缺哪个文件）被 `catch (...)` 吞掉了。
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
    /// 从 ONNX 旁的 .json sidecar 读 class_names（导出脚本会写）。
    explicit OnnxDetector(const QString& onnxPath);

    /// 显式给定类别名（sidecar 不存在时的退路）。
    OnnxDetector(const QString& onnxPath, const QStringList& classNames);

    ~OnnxDetector();
    OnnxDetector(const OnnxDetector&) = delete;
    OnnxDetector& operator=(const OnnxDetector&) = delete;

    /// 跑一次推理，返回按置信度降序、已过滤阈值的检测列表。
    ///
    /// classIdMap 是「类别名 -> 1-based class_id」；缺失的名字退化成
    /// labelId，保证不丢检测。
    QVector<Detection> detect(const PreprocessResult& batch, double confThreshold = 0.25,
                              const QHash<QString, int>& classIdMap = QHash<QString, int>()) const;

    QStringList classNames() const { return classNames_; }
    QString onnxPath() const { return onnxPath_; }

    /// 实际生效的 EP（CPU / CUDA …），检测日志里要能看出这台机器用的是什么。
    QString providers() const;

private:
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