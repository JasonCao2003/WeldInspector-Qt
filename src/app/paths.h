// 路径解析 —— 对应 Python 版 weldinspector/config.py 的 AppPaths / resolve_data_dir。
//
// 目录分两类，别混：
//   * **程序目录** —— 只读为主，放 models/ 权重与随包资源。
//   * **数据目录** —— 所有可写的东西：数据库、原图副本、导出、日志。
//     默认放用户目录，不放程序目录（Program Files / /opt 下普通用户无写权限）。
#pragma once

#include <QString>

namespace weld {

class AppPaths {
public:
    AppPaths() = default;

    /// 按当前运行环境解析路径集合（开发运行 / 打包运行都走这个）。
    static AppPaths create(const QString& dataDirOverride = QString());

    /// 用户在「设置」页选定的数据目录（跨会话持久化）；未设过返回空。
    ///
    /// ⚠️ 本函数在 QApplication 之前就会被调用（create → 解析数据目录），
    ///    因此用**显式 org/app 的 QSettings**——默认 QSettings 依赖
    ///    QCoreApplication 的应用名，那时还不存在。
    static QString configuredDataDir();

    /// 保存用户选定的数据目录。空串 = 清除（回到环境变量 / 默认解析）。
    static void setConfiguredDataDir(const QString& dir);

    /// 整体搬迁数据目录（含数据库文件与 WAL/SHM）。
    ///
    /// 目标必须为空；同盘走 rename（原子、快），跨盘退回「复制 + 删除」。
    /// 目录里存的是**相对路径**，数据库记录不受搬迁影响。
    ///
    /// ⚠️ 调用方应在移动前 `PRAGMA wal_checkpoint(TRUNCATE)`，并把
    ///    -wal / -shm 一并带走 —— 本函数搬的是整个目录内容，自然包含它们。
    ///
    /// @return 成功返回空串；失败返回可直接展示给用户的错误描述。
    static QString moveDataDirectory(const QString& from, const QString& to);

    /// 默认数据目录：Windows 用 %LOCALAPPDATA%，其它用 $XDG_DATA_HOME。
    static QString userDataDir();

    /// 老版本默认的 <程序目录>/data。
    static QString legacyDataDir();

    /// 本次是否因为「老目录里有旧数据」而继续用 <程序目录>/data。
    static bool legacyDataInUse();

    /// 程序所在目录。打包后等于 exe 所在目录。
    static QString appDir();

    /// 定位**随包分发的只读资源**，参数是相对程序根的路径。
    /// 找不到时返回最后一个候选路径（让调用方能把这个路径报给用户）。
    static QString resourcePath(const QString& relative);

    // -- 目录 -------------------------------------------------------------
    QString root;               ///< 程序目录
    QString dataDir;            ///< 数据目录
    QString dbPath;             ///< <data>/weldinspector.db
    QString modelsDir;          ///< <data>/models（可写，模型装到这里）
    QString programModelsDir;   ///< <program>/models（只读，绿色便携摆法）

    QString imagesDir() const { return dataDir + QStringLiteral("/images"); }
    QString previewsDir() const { return dataDir + QStringLiteral("/previews"); }
    QString exportsDir() const { return dataDir + QStringLiteral("/exports"); }
    QString logsDir() const { return dataDir + QStringLiteral("/logs"); }

    /// 创建全部目录（幂等）。
    void ensure() const;

    /// 把配置里的 ONNX 路径解析成绝对路径。找不到返回空串。
    QString resolveOnnx(const QString& onnxPath) const;

    /// 在所有已知位置找 ONNX（不依赖配置里那个路径）。
    ///
    /// 用户最常见的用法是「把模型丢进 models/」，文件名未必正好叫
    /// weld_detector.onnx —— 只认配置里那个名字会误报「没有模型」。
    QString findAnyOnnx(const QString& configured = QString()) const;
};

}  // namespace weld