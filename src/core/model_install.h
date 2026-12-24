#pragma once

#include <QString>

namespace weld {

class AppPaths;
class Repository;

class Database;

struct InstallResult {
    bool ok = false;
    bool locator = false;
    QString installedPath;
    qint64 bytes = 0;
    QString sha256;
    QString message;
};

// 安装 ONNX 模型
InstallResult installModel(const QString& source, const AppPaths& paths,
                           Database* db = nullptr, Repository* repo = nullptr,
                           const QString& expectedSha256 = {});

// 计算文件的 SHA-256（小写十六进制）
QString sha256OfFile(const QString& path, bool* ok = nullptr);

// 从 AA-CLIP 元数据取得异常类别（用于安装后登记）
QStringList classNamesFromSidecar(const QString& onnxPath);

}
