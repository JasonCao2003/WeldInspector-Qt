// 首次启动的种子数据 —— 对应 Python 版 weldinspector/db/seed.py。
//
// ⚠️ 只在相关表**为空**时写入，绝不覆盖用户已有数据 —— 这是「打开旧库继续用」
//    的前提之一。
#pragma once

namespace weld {

class Database;

class Repository;

/// 表为空时写入种子数据（标准 / 评定配置 / 判据 / 默认设置）。
///
/// repo 为空时直接写 SQL；有 repo 时走它的 API，保证字段白名单一致。
void seedIfEmpty(Database& db, Repository* repo = nullptr);

/// 各自的单独入口（供测试逐项验证）。
void seedSettings(Database& db);
void seedStandards(Database& db, Repository* repo = nullptr);
void seedRules(Database& db, Repository* repo = nullptr);
void seedAppSettings(Database& db);

}  // namespace weld