#pragma once

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonValue>
#include <QRecursiveMutex>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

struct sqlite3;

namespace weld {

// 本地时间字符串，全库统一用这个格式
QString now();

class Database {
public:
    // 打开（必要时创建）数据库
    explicit Database(const QString& path);
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    // 执行 schema.sql（全部是 IF NOT EXISTS，可重复调用）
    void initSchema();

    QString path() const { return path_; }

    class Transaction {
    public:
        explicit Transaction(Database& db);
        ~Transaction();
        Transaction(const Transaction&) = delete;
        Transaction& operator=(const Transaction&) = delete;
        Transaction(Transaction&& other) noexcept;
        Transaction& operator=(Transaction&& other) noexcept;
        void commit();

    private:
        Database* db_;
        bool done_ = false;
    };
    [[nodiscard]] Transaction transaction() { return Transaction(*this); }

    class Guard {
    public:
        explicit Guard(const Database& db) : db_(&db) { db_->mutex_.lock(); }
        ~Guard() { db_->mutex_.unlock(); }
        Guard(const Guard&) = delete;
        Guard& operator=(const Guard&) = delete;

    private:
        const Database* db_;
    };


    bool execute(const QString& sql, const QVariantList& params = {});
    bool executemany(const QString& sql, const QList<QVariantList>& rows);

    // 查多行，返回 list[dict]
    QVector<QVariantMap> query(const QString& sql, const QVariantList& params = {}) const;

    // 查单行；无结果返回空 map（用 isEmpty() 判断）
    QVariantMap queryOne(const QString& sql, const QVariantList& params = {});

    // 取第一行第一列
    QVariant scalar(const QString& sql, const QVariantList& params = {},
                    const QVariant& fallback = QVariant()) const;

    // 插入并返回 rowid
    qint64 insert(const QString& sql, const QVariantList& params = {});

    // 最后一次错误信息
    QString lastError() const { return lastError_; }

    void close();


    // 读设置项
    QVariant getSetting(const QString& key, const QVariant& fallback = QVariant()) const;

    // 写设置项
    void setSetting(const QString& key, const QVariant& value);

    QVariantMap allSettings() const;

private:
    friend class Transaction;
    friend class Guard;

    // 执行语句并返回错误码（调用方需持有锁）
    int execLocked(const QString& sql, const QVariantList& params, bool* ok);

    // 读并执行一个 schema 脚本；成功返回 true，失败原因写进 lastError_
    bool runSchema(const QString& path);

    QString path_;
    sqlite3* handle_ = nullptr;
    mutable QRecursiveMutex mutex_;
    mutable QString lastError_;
};

}