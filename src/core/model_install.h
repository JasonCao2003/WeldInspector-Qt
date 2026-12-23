// 安装定位模型或缺陷模型，只有缺陷模型登记为当前模型。
#pragma once

#include <QString>

namespace weld {

class AppPaths;
class Repository;

class Database;

/// 安装结果。
struct InstallResult {
    bool ok = false;
    bool locator = false;
    QString installedPath;  ///< 装好后的绝对路径
    qint64 bytes = 0;
    QString sha256;
    QString message;
};

/// 安装 ONNX 模型。
///
/// source 为本地 ONNX 路径，同目录必须有同名 JSON 或 metadata.json。
/// expectedSha256 非空时校验 SHA-256；失败时不覆盖已有文件。
///
/// 安装时将元数据保存为与 ONNX 同名的 .json。
InstallResult installModel(const QString& source, const AppPaths& paths,
                           Database* db = nullptr, Repository* repo = nullptr,
                           const QString& expectedSha256 = {});

/// 计算文件的 SHA-256（小写十六进制）。
QString sha256OfFile(const QString& path, bool* ok = nullptr);

/// 从 AA-CLIP 元数据取得异常类别（用于安装后登记）。无效时返回空表。
QStringList classNamesFromSidecar(const QString& onnxPath);

}  // namespace weld
