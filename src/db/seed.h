#pragma once

namespace weld {

class Database;

class Repository;

// 表为空时写入种子数据（标准 / 评定配置 / 判据 / 默认设置）
void seedIfEmpty(Database& db, Repository* repo = nullptr);

// 各自的单独入口（供测试逐项验证）
void seedSettings(Database& db);
void seedStandards(Database& db, Repository* repo = nullptr);
void seedRules(Database& db, Repository* repo = nullptr);
void seedAppSettings(Database& db);

}