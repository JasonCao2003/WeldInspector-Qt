#include "core/model_install.h"

#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>

#include "app/logging.h"
#include "app/paths.h"
#include "core/infer.h"
#include "db/database.h"
#include "db/repository.h"

namespace weld {
namespace {

constexpr const char* kLogger = "weldinspector.model_install";

/// 下载的临时文件名后缀。与 Python 版一致：下完再原子改名，
/// 中断时留下 .part 供下次续传。
QString partPath(const QString& target) { return target + QStringLiteral(".part"); }

/// 从 URL 里取文件名，去掉查询串。
QString fileNameFromUrl(const QUrl& url) {
    const QString name = url.fileName();
    if (!name.isEmpty()) return name;
    return QStringLiteral("model.onnx");
}

}  // namespace

QString sha256OfFile(const QString& path, bool* ok) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (ok) *ok = false;
        return {};
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) {
        if (ok) *ok = false;
        return {};
    }
    if (ok) *ok = true;
    return QString::fromLatin1(hash.result().toHex());
}

QStringList classNamesFromSidecar(const QString& onnxPath) {
    const QString sidecar = QFileInfo(onnxPath).absolutePath() + QLatin1Char('/') +
                            QFileInfo(onnxPath).completeBaseName() + QStringLiteral(".json");
    QFile file(sidecar);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    QStringList names;
    for (const QJsonValue& value :
         doc.object().value(QStringLiteral("class_names")).toArray()) {
        names << value.toString();
    }
    return names;
}

InstallResult installModel(const QString& source, const AppPaths& paths, Database* db,
                           Repository* repo, const QString& expectedSha256) {
    InstallResult result;
    QDir().mkpath(paths.modelsDir);

    const QUrl url(source);
    const bool remote = url.scheme() == QStringLiteral("http") ||
                        url.scheme() == QStringLiteral("https");

    QString target;
    QString temp;
    QString digest;

    if (remote) {
        target = paths.modelsDir + QLatin1Char('/') + fileNameFromUrl(url);
        temp = partPath(target);

        QNetworkAccessManager manager;
        QNetworkRequest request(url);
        request.setHeader(QNetworkRequest::UserAgentHeader,
                          QStringLiteral("WeldInspector/1.0"));

        // 断点续传：已有 .part 就带 Range，服务器支持就接着下。
        QFile partial(temp);
        const qint64 existing = partial.size();
        if (existing > 0 && partial.open(QIODevice::Append)) {
            request.setRawHeader("Range", QByteArrayLiteral("bytes=") +
                                              QByteArray::number(existing) + '-');
            Logger::instance().app(QStringLiteral("INFO"), QLatin1String(kLogger),
                                   QStringLiteral("断点续传：已有 %1 MB").arg(existing / 1024 / 1024));
        } else {
            partial.close();
        }

        QNetworkReply* reply = manager.get(request);
        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        // 没有总时长上限，但单次空闲超时交给 QNAM 默认值（30s）。
        QTimer::singleShot(30 * 60 * 1000, &loop, &QEventLoop::quit);
        loop.exec();

        if (reply->error() != QNetworkReply::NoError) {
            // 416 = 服务器不接受 Range，只能从头下。
            if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 416) {
                QFile::remove(temp);
                reply->deleteLater();
                return installModel(source, paths, db, repo, expectedSha256);
            }
            result.message = QStringLiteral("下载失败：%1").arg(reply->errorString());
            Logger::instance().app(QStringLiteral("ERROR"), QLatin1String(kLogger), result.message);
            reply->deleteLater();
            return result;
        }

        // 200 = 服务器忽略了 Range，整份重下，必须从 0 追加而不是接着写。
        const int status =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 200) QFile::remove(temp);

        if (!partial.open(status == 206 && existing > 0 ? QIODevice::Append
                                                        : QIODevice::WriteOnly)) {
            result.message = QStringLiteral("无法写入临时文件：%1").arg(partial.errorString());
            reply->deleteLater();
            return result;
        }

        // 边下边写，同时累计哈希 —— 393MB 的模型不能全进内存。
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (status != 206 || existing == 0) {
            hash.reset();
        } else {
            // 续传时把已有部分先喂进哈希，否则算出来的值是残缺的。
            QFile existingFile(temp);
            if (existingFile.open(QIODevice::ReadOnly)) hash.addData(&existingFile);
        }

        QEventLoop drain;
        QObject::connect(reply, &QNetworkReply::readyRead, reply,
                         [reply, &partial, &hash] {
                             const QByteArray chunk = reply->readAll();
                             partial.write(chunk);
                             hash.addData(chunk);
                         });
        QObject::connect(reply, &QNetworkReply::finished, &drain, &QEventLoop::quit);
        drain.exec();

        partial.close();
        reply->deleteLater();

        digest = QString::fromLatin1(hash.result().toHex());

        // 校验通过才原子改名：不匹配就别留下一个「看着能用」的坏模型。
        if (!expectedSha256.isEmpty() &&
            digest.compare(expectedSha256, Qt::CaseInsensitive) != 0) {
            QFile::remove(temp);
            result.message = QStringLiteral("SHA-256 不匹配：期望 %1，实际 %2")
                                 .arg(expectedSha256.toLower(), digest);
            Logger::instance().app(QStringLiteral("ERROR"), QLatin1String(kLogger),
                                   QStringLiteral("模型校验失败 %1").arg(result.message));
            return result;
        }
        if (QFile::exists(target) && !QFile::remove(target)) {
            result.message = QStringLiteral("无法覆盖已存在的模型：%1").arg(target);
            return result;
        }
        if (!QFile::rename(temp, target)) {
            result.message = QStringLiteral("改名失败：%1 -> %2").arg(temp, target);
            return result;
        }
    } else {
        const QFileInfo sourceInfo(source);
        if (!sourceInfo.exists() || !sourceInfo.isFile()) {
            result.message = QStringLiteral("找不到模型文件：%1").arg(source);
            return result;
        }
        target = paths.modelsDir + QLatin1Char('/') + sourceInfo.fileName();

        bool copyOk = false;
        digest = sha256OfFile(source, &copyOk);
        if (!copyOk) {
            result.message = QStringLiteral("无法读取模型文件：%1").arg(source);
            return result;
        }
        if (!expectedSha256.isEmpty() &&
            digest.compare(expectedSha256, Qt::CaseInsensitive) != 0) {
            result.message = QStringLiteral("SHA-256 不匹配：期望 %1，实际 %2")
                                 .arg(expectedSha256.toLower(), digest);
            return result;
        }
        if (QFile::exists(target) && !QFile::remove(target)) {
            result.message = QStringLiteral("无法覆盖已存在的模型：%1").arg(target);
            return result;
        }
        if (!QFile::copy(source, target)) {
            result.message = QStringLiteral("复制失败：%1 -> %2").arg(source, target);
            return result;
        }
    }

    // 自动带 sidecar：.onnx 没有 .json 时推理只能出未知类别。
    const QString sidecarTarget =
        paths.modelsDir + QLatin1Char('/') +
        QFileInfo(target).completeBaseName() + QStringLiteral(".json");
    if (!QFileInfo::exists(sidecarTarget)) {
        const QString sourceSidecar =
            QFileInfo(source).absolutePath() + QLatin1Char('/') +
            QFileInfo(source).completeBaseName() + QStringLiteral(".json");
        if (QFileInfo::exists(sourceSidecar)) QFile::copy(sourceSidecar, sidecarTarget);
    }

    result.ok = true;
    result.installedPath = target;
    result.sha256 = digest;
    result.bytes = QFileInfo(target).size();

    Logger::instance().app(QStringLiteral("INFO"), QLatin1String(kLogger),
                           QStringLiteral("模型已安装 %1（%2 MB，sha256=%3）")
                               .arg(target)
                               .arg(result.bytes / 1024 / 1024)
                               .arg(digest.left(16)));

    // 装完登记并激活 —— 「丢进 models/ 就该能用」是核心体验。
    if (db != nullptr && repo != nullptr) {
        const QStringList names = classNamesFromSidecar(target);
        const qint64 modelId = repo->registerModel(
            QFileInfo(target).completeBaseName(), QStringLiteral("1.0.0"),
            QFileInfo(target).fileName(), names, QString(), 0.25, 0.45, 0.001, 100,
            std::nullopt, /*isActive=*/true);
        repo->setActiveModel(modelId);
        db->setSetting(QStringLiteral("onnx_path"), QFileInfo(target).fileName());
        // 存文件名而非绝对路径：换机器 / 挪目录后仍能解析到。
        Logger::instance().app(QStringLiteral("INFO"), QLatin1String(kLogger),
                               QStringLiteral("模型已登记并激活 model_id=%1，类别 %2 个")
                                   .arg(modelId)
                                   .arg(names.size()));
    }
    return result;
}

}  // namespace weld