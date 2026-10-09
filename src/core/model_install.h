// 模型安装 —— 对应 Python 版 weldinspector/model_install.py。
//
// 支持两种来源：
//   * **本地拷贝** —— 把用户拖进来的 .onnx 复制进 models/。
//   * **HTTP(S) 下载** —— 断点续传（Range + .part）、边下边算 SHA-256、
//     原子改名、自动带 .json sidecar。
//
// 模型 393MB，不随包分发（塞进安装包会让每次启动都被杀软扫一遍，
// 换模型还要重新出整包）。所以安装这一步是现场必经流程，必须稳。
#pragma once

#include <QString>

namespace weld {

class AppPaths;
class Repository;

class Database;

/// 安装结果。
struct InstallResult {
    bool ok = false;
    QString installedPath;  ///< 装好后的绝对路径
    qint64 bytes = 0;
    QString sha256;
    QString message;
};

/// 安装 ONNX 模型。
///
/// source 为 http(s):// 开头时走下载，否则按本地路径处理。
/// expectedSha256 为空表示不校验；给了就必须在下载过程中核对，不匹配即删临时文件。
///
/// 装完自动把同名 .json sidecar 一起放进 models/，否则推理结果会是未知类别。
InstallResult installModel(const QString& source, const AppPaths& paths,
                           Database* db = nullptr, Repository* repo = nullptr,
                           const QString& expectedSha256 = {});

/// 计算文件的 SHA-256（小写十六进制）。
QString sha256OfFile(const QString& path, bool* ok = nullptr);

/// 从 ONNX 旁的 .json 读 class_names（用于安装后登记）。读不到返回空表。
QStringList classNamesFromSidecar(const QString& onnxPath);

}  // namespace weld