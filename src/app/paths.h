#pragma once

#include <QString>

namespace weld {

class AppPaths {
public:
    AppPaths() = default;

    // 按当前运行环境解析路径集合（开发运行 / 打包运行都走这个）
    static AppPaths create(const QString& dataDirOverride = QString());

    // 用户在「设置」页选定的数据目录（跨会话持久化）；未设过返回空
    static QString configuredDataDir();

    // 保存用户选定的数据目录
    static void setConfiguredDataDir(const QString& dir);

    // 整体搬迁数据目录（含数据库文件与 WAL/SHM）
    static QString moveDataDirectory(const QString& from, const QString& to);

    // 程序所在目录
    static QString appDir();

    // 定位随包分发的只读资源，参数是相对程序根的路径
    static QString resourcePath(const QString& relative);

    QString root;
    QString dataDir;
    QString dbPath;
    QString modelsDir;
    QString programModelsDir;

    QString imagesDir() const { return dataDir + QStringLiteral("/images"); }
    QString previewsDir() const { return dataDir + QStringLiteral("/previews"); }
    QString exportsDir() const { return dataDir + QStringLiteral("/exports"); }
    QString logsDir() const { return dataDir + QStringLiteral("/logs"); }

    // 创建全部目录（幂等）
    void ensure() const;

    // 把配置里的 ONNX 路径解析成绝对路径
    QString resolveOnnx(const QString& onnxPath) const;

    // 在所有已知位置找 ONNX（不依赖配置里那个路径）
    QString findAnyOnnx(const QString& configured = QString()) const;
};

}
