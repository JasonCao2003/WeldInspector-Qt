// SQLite 连接与 schema 初始化 —— 对应 Python 版 weldinspector/db/database.py。
//
// 设计要点：
//   * **单连接 + 互斥锁**。GUI 主线程与推理子线程共用一个 Database 实例，
//     串行化后比连接池简单得多。
//   * **WAL**。让「推理线程写结果」与「UI 线程读列表」不互相阻塞。
//   * **外键强制开启**。SQLite 默认 foreign_keys=OFF，不显式打开的话
//     ON DELETE CASCADE 根本不生效。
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

/// 本地时间字符串，全库统一用这个格式。
QString now();

class Database {
public:
    /// 打开（必要时创建）数据库。父目录会自动创建。
    explicit Database(const QString& path);
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    /// 执行 schema.sql（全部是 IF NOT EXISTS，可重复调用）。
    ///
    /// 找不到脚本时明确报错并把**所有**候选路径打出来 ——
    /// 静默建出一个空库更难查（表不存在，报错点在几百行之后）。
    void initSchema();

    QString path() const { return path_; }

    /// 显式事务。析构时若未提交则回滚（RAII，免得到处写 try/catch）。
    ///
    /// ⚠️ Transaction 在**持有互斥锁的整个期间**独占连接：析构前其它线程
    ///    的 execute() 会阻塞。这样多语句写入才是原子的。
    ///    因此不要在事务里调用会再次进入同一个 Database 的方法。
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

    /// 递归锁的 RAII 包装（供内部与事务实现使用）。
    ///
    /// 从 const 方法进入时也允许加锁：mutex_ 声明为 mutable。
    class Guard {
    public:
        explicit Guard(const Database& db) : db_(&db) { db_->mutex_.lock(); }
        ~Guard() { db_->mutex_.unlock(); }
        Guard(const Guard&) = delete;
        Guard& operator=(const Guard&) = delete;

    private:
        const Database* db_;
    };

    // -- 基础读写 ---------------------------------------------------------

    bool execute(const QString& sql, const QVariantList& params = {});
    bool executemany(const QString& sql, const QList<QVariantList>& rows);

    /// 查多行，返回 list[dict]。
    QVector<QVariantMap> query(const QString& sql, const QVariantList& params = {}) const;

    /// 查单行；无结果返回空 map（用 isEmpty() 判断）。
    QVariantMap queryOne(const QString& sql, const QVariantList& params = {});

    /// 取第一行第一列。无值返回 fallback。
    QVariant scalar(const QString& sql, const QVariantList& params = {},
                    const QVariant& fallback = QVariant()) const;

    /// 插入并返回 rowid。
    qint64 insert(const QString& sql, const QVariantList& params = {});

    /// 最后一次错误信息。
    QString lastError() const { return lastError_; }

    void close();

    // -- 设置项 -----------------------------------------------------------

    /// 读设置项。JSON 字符串会自动反序列化。
    QVariant getSetting(const QString& key, const QVariant& fallback = QVariant()) const;

    /// 写设置项。QVariantMap / QVariantList 会序列化成 JSON。
    void setSetting(const QString& key, const QVariant& value);

    QVariantMap allSettings() const;

private:
    friend class Transaction;
    friend class Guard;

    /// 执行语句并返回错误码（调用方需持有锁）。
    int execLocked(const QString& sql, const QVariantList& params, bool* ok);

    /// 读并执行一个 schema 脚本；成功返回 true，失败原因写进 lastError_。
    bool runSchema(const QString& path);

    QString path_;
    sqlite3* handle_ = nullptr;
    /// 递归而非普通互斥量：事务对象在持锁期间调用的内部方法会再次取锁。
    mutable QRecursiveMutex mutex_;
    /// 查询类方法虽为 const，仍需回填错误信息，故为 mutable。
    mutable QString lastError_;
};

}  // namespace weld