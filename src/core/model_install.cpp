#include "core/model_install.h"
#include "core/aaclip.h"
#include "core/infer.h"
#include "core/weld_locator.h"
#include "app/paths.h"
#include "db/database.h"
#include "db/repository.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QUrl>

namespace weld {
QString sha256OfFile(const QString& path, bool* ok) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { if(ok)*ok=false; return {}; }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) { if(ok)*ok=false; return {}; }
    if(ok)*ok=true;
    return QString::fromLatin1(hash.result().toHex());
}
QStringList classNamesFromSidecar(const QString& path) {
    try { return ModelConfig::fromJson(readModelMetadata(path)).classes; }
    catch(const std::exception&) { return {}; }
}

InstallResult installModel(const QString& source, const AppPaths& paths, Database* db,
                          Repository* repo, const QString& expectedSha256) {
    InstallResult result;
    try {
        if (QUrl(source).scheme()==QStringLiteral("http") || QUrl(source).scheme()==QStringLiteral("https"))
            throw InferError(QStringLiteral("请先下载 ONNX 和元数据，再从本地导入"));
        const QFileInfo sourceInfo(source);
        if (!sourceInfo.isFile()) throw InferError(QStringLiteral("模型文件不存在：%1").arg(source));
        const auto metadata=readModelMetadata(source);
        result.locator = metadata["model_type"]=="yolo_obb";
        if (!result.locator && sourceInfo.fileName().compare("weld_obb.onnx",Qt::CaseInsensitive)==0)
            throw InferError(QStringLiteral("weld_obb.onnx 保留给焊缝定位模型"));
        const auto config=result.locator ? ModelConfig{} : ModelConfig::fromJson(metadata);
        bool ok=false;
        result.sha256=sha256OfFile(source,&ok);
        if(!ok) throw InferError(QStringLiteral("无法读取模型：%1").arg(source));
        if(!expectedSha256.isEmpty() && expectedSha256.compare(result.sha256,Qt::CaseInsensitive)!=0)
            throw InferError(QStringLiteral("模型 SHA-256 不匹配"));
        // Validate the graph before changing files or persisted active-model state.
        if (result.locator) { WeldLocator validated(source); }
        else { OnnxDetector validated(source); }
        if(!QDir().mkpath(paths.modelsDir)) throw InferError(QStringLiteral("无法创建模型目录"));
        const QString target=paths.modelsDir+QLatin1Char('/')+(result.locator ? QStringLiteral("weld_obb.onnx") : sourceInfo.fileName());
        const QString targetMeta=paths.modelsDir+QLatin1Char('/')+QFileInfo(target).completeBaseName()+QStringLiteral(".json");
        const QByteArray bytes=QJsonDocument(metadata).toJson();
        QSaveFile metaFile(targetMeta);
        if(!metaFile.open(QIODevice::WriteOnly) || metaFile.write(bytes)!=bytes.size())
            throw InferError(QStringLiteral("无法暂存模型元数据"));
        if(sourceInfo.canonicalFilePath()!=QFileInfo(target).canonicalFilePath()) {
            QFile input(source); QSaveFile output(target);
            if(!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly))
                throw InferError(QStringLiteral("无法暂存模型文件"));
            while(!input.atEnd()) {
                const auto chunk=input.read(1024*1024);
                if(chunk.isEmpty() || output.write(chunk)!=chunk.size())
                    throw InferError(QStringLiteral("复制模型失败"));
            }
            if(!output.commit())throw InferError(QStringLiteral("保存模型失败"));
        }
        if(!metaFile.commit())throw InferError(QStringLiteral("保存模型元数据失败"));
        result.installedPath=target;
        result.bytes=QFileInfo(target).size();
        if(!result.locator && db && repo) {
            const auto names = config.classes;
            const auto id=repo->registerModel(sourceInfo.completeBaseName(),QStringLiteral("1.0.0"),
                sourceInfo.fileName(),names,QString(),config.threshold(),.45,.001,100,std::nullopt,true);
            repo->syncDefectClasses(names);repo->setActiveModel(id);
            db->setSetting(QStringLiteral("onnx_path"),sourceInfo.fileName());
        }
        result.ok=true;
        result.message=QStringLiteral("模型及元数据已验证并安装");
    } catch(const std::exception& error) { result.message=QString::fromUtf8(error.what()); }
    return result;
}
} // namespace weld
