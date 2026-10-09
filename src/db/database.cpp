#include "db/database.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <sqlite3.h>

#include <stdexcept>

#include "app/paths.h"

namespace weld {
namespace {

/// sqlite3_stmt 的 RAII 包装：构造时 prepare，析构时 finalize。
class Statement {
public:
    Statement(sqlite3* db, const QByteArray& sql) {
        if (sqlite3_prepare_v2(db, sql.constData(), sql.size(), &stmt_, nullptr) !=
            SQLITE_OK) {
            stmt_ = nullptr;
        }
    }
    ~Statement() {
        if (stmt_) sqlite3_finalize(stmt_);
    }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    bool valid() const { return stmt_ != nullptr; }
    sqlite3_stmt* get() const { return stmt_; }

private:
    sqlite3_stmt* stmt_ = nullptr;
};

/// 把 QVariant 绑到 stmt 上（第 1 个参数下标从 1 开始）。
void bindValue(sqlite3_stmt* stmt, int index, const QVariant& value) {
    switch (value.typeId()) {
        case qMetaTypeId<int>():
        case qMetaTypeId<qint64>():
            sqlite3_bind_int64(stmt, index, value.toLongLong());
            break;
        case qMetaTypeId<uint>():
        case qMetaTypeId<quint64>():
            sqlite3_bind_int64(stmt, index,
                                static_cast<sqlite3_int64>(value.toULongLong()));
            break;
        case qMetaTypeId<double>():
        case qMetaTypeId<float>():
            sqlite3_bind_double(stmt, index, value.toDouble());
            break;
        case qMetaTypeId<bool>():
            sqlite3_bind_int(stmt, index, value.toBool() ? 1 : 0);
            break;
        default: {
            // 空值必须绑 null，不能绑空串 —— 否则 NOT NULL 判断与
            // 「三态 is_over_limit」都会失真。
            if (!value.isValid() || value.isNull()) {
                sqlite3_bind_null(stmt, index);
            } else {
                const QByteArray text = value.toString().toUtf8();
                sqlite3_bind_text(stmt, index, text.constData(), text.size(),
                                  SQLITE_TRANSIENT);
            }
            break;
        }
    }
}

/// 按列名取一行。sqlite3_column_name 在有行时才有效。
QVariantMap readRow(sqlite3_stmt* stmt) {
    QVariantMap row;
    const int count = sqlite3_column_count(stmt);
    for (int i = 0; i < count; ++i) {
        const char* name = sqlite3_column_name(stmt, i);
        if (name == nullptr) continue;
        const QString key = QString::fromUtf8(name);

        switch (sqlite3_column_type(stmt, i)) {
            case SQLITE_INTEGER:
                row.insert(key, sqlite3_column_int64(stmt, i));
                break;
            case SQLITE_FLOAT:
                row.insert(key, sqlite3_column_double(stmt, i));
                break;
            case SQLITE_NULL:
                // 保留 key 但值为 null —— 调用方据此区分「空」与「不存在」。
                row.insert(key, QVariant());
                break;
            default: {
                const unsigned char* text = sqlite3_column_text(stmt, i);
                const int bytes = sqlite3_column_bytes(stmt, i);
                row.insert(key, QString::fromUtf8(reinterpret_cast<const char*>(text),
                                                  bytes));
                break;
            }
        }
    }
    return row;
}

/// 字符串像 JSON 就解，否则原样返回。
QVariant maybeJson(const QVariant& raw) {
    if (!raw.isValid() || raw.isNull()) return raw;
    const QString text = raw.toString().trimmed();
    if (text.size() < 2) return raw;
    const QChar first = text.front();
    const QChar last = text.back();
    if (!((first == QLatin1Char('[') && last == QLatin1Char(']')) ||
          (first == QLatin1Char('{') && last == QLatin1Char('}'))))
        return raw;
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError) return raw;
    if (doc.isArray()) return doc.array().toVariantList();
    if (doc.isObject()) return doc.object().toVariantMap();
    return raw;
}

}  // namespace

QString now() {
    return QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

Database::Database(const QString& path) : path_(QFileInfo(path).absoluteFilePath()) {
    QDir().mkpath(QFileInfo(path_).absolutePath());

    if (sqlite3_open(path_.toUtf8().constData(), &handle_) != SQLITE_OK) {
        const QString message = handle_ ? QString::fromUtf8(sqlite3_errmsg(handle_))
                                        : QStringLiteral("未知错误");
        if (handle_) {
            sqlite3_close(handle_);
            handle_ = nullptr;
        }
        throw std::runtime_error((QStringLiteral("打开数据库失败：") + message).toStdString());
    }

    Guard guard(*this);
    execLocked(QStringLiteral("PRAGMA foreign_keys = ON"), {}, nullptr);
    // WAL：读写不互相阻塞。
    execLocked(QStringLiteral("PRAGMA journal_mode = WAL"), {}, nullptr);
    execLocked(QStringLiteral("PRAGMA synchronous = NORMAL"), {}, nullptr);
}

Database::~Database() {
    close();
}

void Database::close() {
    Guard guard(*this);
    if (handle_) {
        sqlite3_close(handle_);
        handle_ = nullptr;
    }
}

void Database::initSchema() {
    // 三处候选，依次兜底：
    //   1. 编译期 WELD_SCHEMA_SQL_PATH（开发 / 构建树，最可靠）
    //   2. AppPaths::resourcePath（打包后：exe 同级或 share/ 下）
    //   3. 两者都找不到 —— 明确报错并把**所有**候选路径打出来，
    //      比一句「找不到资源」有用得多。
    QStringList tried;
#ifdef WELD_SCHEMA_SQL_PATH
    const QString compiled = QStringLiteral(WELD_SCHEMA_SQL_PATH);
    tried << compiled;
    if (QFileInfo::exists(compiled)) {
        if (runSchema(compiled)) return;
    }
#endif

    const QString relative = QStringLiteral("schema.sql");
    const QString resolved = AppPaths::resourcePath(relative);
    tried << resolved;
    if (QFileInfo::exists(resolved) && runSchema(resolved)) return;

    lastError_ = QStringLiteral("找不到建表脚本。已尝试：%1。"
                                "打包时确认 src/resources/schema.sql 已随产物分发。")
                     .arg(tried.join(QStringLiteral("、")));
    throw std::runtime_error(lastError_.toStdString());
}

bool Database::runSchema(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        lastError_ = QStringLiteral("无法打开建表脚本：%1").arg(path);
        return false;
    }
    const QString script = QString::fromUtf8(file.readAll());
    if (script.trimmed().isEmpty()) {
        lastError_ = QStringLiteral("建表脚本是空文件：%1").arg(path);
        return false;
    }

    Guard guard(*this);
    // executescript 一次跑完整脚本（含触发器），失败时整段不生效。
    char* message = nullptr;
    if (sqlite3_exec(handle_, script.toUtf8().constData(), nullptr, nullptr, &message) !=
        SQLITE_OK) {
        lastError_ = QStringLiteral("初始化 schema 失败（%1）：%2")
                         .arg(path, message ? QString::fromUtf8(message)
                                            : QStringLiteral("未知错误"));
        if (message) sqlite3_free(message);
        return false;
    }
    return true;
}

int Database::execLocked(const QString& sql, const QVariantList& params, bool* ok) {
    lastError_.clear();

    const QByteArray raw = sql.toUtf8();
    Statement stmt(handle_, raw);
    if (!stmt.valid()) {
        lastError_ = QString::fromUtf8(sqlite3_errmsg(handle_));
        if (ok) *ok = false;
        return SQLITE_ERROR;
    }

    for (int i = 0; i < params.size(); ++i) bindValue(stmt.get(), i + 1, params.at(i));

    const int step = sqlite3_step(stmt.get());
    if (step != SQLITE_DONE && step != SQLITE_ROW) {
        lastError_ = QString::fromUtf8(sqlite3_errmsg(handle_));
        if (ok) *ok = false;
        return step;
    }
    if (ok) *ok = true;
    return SQLITE_OK;
}

bool Database::execute(const QString& sql, const QVariantList& params) {
    Guard guard(*this);
    bool ok = false;
    execLocked(sql, params, &ok);
    return ok;
}

bool Database::executemany(const QString& sql, const QList<QVariantList>& rows) {
    for (const QVariantList& row : rows)
        if (!execute(sql, row)) return false;
    return true;
}

QVector<QVariantMap> Database::query(const QString& sql, const QVariantList& params) const {
    Guard guard(*this);
    QVector<QVariantMap> rows;

    const QByteArray raw = sql.toUtf8();
    Statement stmt(handle_, raw);
    if (!stmt.valid()) {
        lastError_ = QString::fromUtf8(sqlite3_errmsg(handle_));
        return rows;
    }
    for (int i = 0; i < params.size(); ++i) bindValue(stmt.get(), i + 1, params.at(i));

    int step = SQLITE_ROW;
    while ((step = sqlite3_step(stmt.get())) == SQLITE_ROW) rows.append(readRow(stmt.get()));
    if (step != SQLITE_DONE) lastError_ = QString::fromUtf8(sqlite3_errmsg(handle_));
    return rows;
}

QVariantMap Database::queryOne(const QString& sql, const QVariantList& params) {
    Guard guard(*this);
    const QByteArray raw = sql.toUtf8();
    Statement stmt(handle_, raw);
    if (!stmt.valid()) {
        lastError_ = QString::fromUtf8(sqlite3_errmsg(handle_));
        return {};
    }
    for (int i = 0; i < params.size(); ++i) bindValue(stmt.get(), i + 1, params.at(i));
    if (sqlite3_step(stmt.get()) != SQLITE_ROW) return {};
    return readRow(stmt.get());
}

QVariant Database::scalar(const QString& sql, const QVariantList& params,
                          const QVariant& fallback) const {
    Guard guard(*this);
    const QByteArray raw = sql.toUtf8();
    Statement stmt(handle_, raw);
    if (!stmt.valid()) {
        lastError_ = QString::fromUtf8(sqlite3_errmsg(handle_));
        return fallback;
    }
    for (int i = 0; i < params.size(); ++i) bindValue(stmt.get(), i + 1, params.at(i));
    if (sqlite3_step(stmt.get()) != SQLITE_ROW) return fallback;

    switch (sqlite3_column_type(stmt.get(), 0)) {
        case SQLITE_INTEGER: return sqlite3_column_int64(stmt.get(), 0);
        case SQLITE_FLOAT: return sqlite3_column_double(stmt.get(), 0);
        case SQLITE_NULL: return fallback;
        default: {
            const unsigned char* text = sqlite3_column_text(stmt.get(), 0);
            const int bytes = sqlite3_column_bytes(stmt.get(), 0);
            return QString::fromUtf8(reinterpret_cast<const char*>(text), bytes);
        }
    }
}

qint64 Database::insert(const QString& sql, const QVariantList& params) {
    Guard guard(*this);
    bool ok = false;
    execLocked(sql, params, &ok);
    return ok ? sqlite3_last_insert_rowid(handle_) : 0;
}

Database::Transaction::Transaction(Database& db) : db_(&db) {
    // 先取锁再 BEGIN：整个事务期间独占连接，多语句写入才是原子的。
    db_->mutex_.lock();
    bool ok = false;
    db_->execLocked(QStringLiteral("BEGIN"), {}, &ok);
    if (!ok) done_ = true;  // BEGIN 失败就不要在析构里再 ROLLBACK
}

Database::Transaction::Transaction(Transaction&& other) noexcept
    : db_(other.db_), done_(other.done_) {
    other.db_ = nullptr;
    other.done_ = true;
}

Database::Transaction& Database::Transaction::operator=(Transaction&& other) noexcept {
    if (this != &other) {
        if (!done_ && db_) db_->execute(QStringLiteral("ROLLBACK"));
        db_ = other.db_;
        done_ = other.done_;
        other.db_ = nullptr;
        other.done_ = true;
    }
    return *this;
}

void Database::Transaction::commit() {
    if (done_ || !db_) return;
    done_ = true;
    db_->execute(QStringLiteral("COMMIT"));
    db_->mutex_.unlock();
}

Database::Transaction::~Transaction() {
    if (!db_) return;
    if (!done_) db_->execute(QStringLiteral("ROLLBACK"));
    db_->mutex_.unlock();
    db_ = nullptr;
}

QVariant Database::getSetting(const QString& key, const QVariant& fallback) const {
    const QVariant raw =
        scalar(QStringLiteral("SELECT value FROM app_setting WHERE key = ?"), {key});
    if (!raw.isValid() || raw.isNull()) return fallback;
    return maybeJson(raw);
}

void Database::setSetting(const QString& key, const QVariant& value) {
    QString raw;
    switch (value.typeId()) {
        case qMetaTypeId<bool>():
            raw = value.toBool() ? QStringLiteral("True") : QStringLiteral("False");
            break;
        case qMetaTypeId<double>():
        case qMetaTypeId<float>():
            raw = QString::number(value.toDouble());
            break;
        default:
            if (value.typeId() == qMetaTypeId<QVariantMap>() ||
                value.typeId() == qMetaTypeId<QVariantList>()) {
                raw = QString::fromUtf8(
                    QJsonDocument::fromVariant(value).toJson(QJsonDocument::Compact));
            } else {
                raw = value.toString();
            }
            break;
    }

    execute(QStringLiteral("INSERT INTO app_setting(key, value, updated_at) VALUES(?, ?, ?) "
                           "ON CONFLICT(key) DO UPDATE SET value = excluded.value, "
                           "updated_at = excluded.updated_at"),
            {key, raw, now()});
}

QVariantMap Database::allSettings() const {
    QVariantMap result;
    for (const QVariantMap& row :
         query(QStringLiteral("SELECT key, value FROM app_setting"))) {
        result.insert(row.value(QStringLiteral("key")).toString(),
                      maybeJson(row.value(QStringLiteral("value"))));
    }
    return result;
}

}  // namespace weld