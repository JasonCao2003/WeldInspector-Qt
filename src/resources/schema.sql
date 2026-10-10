-- 单机版数据库 schema（SQLite）
--
-- 只保留三个功能所需：智能评片 / 人工复核 / 历史任务 + 设置。
-- 与服务端 MySQL 的差异都刻意写在这里，方便对照：
--   * 去掉 user / role —— 单机版没有登录，操作人只是一个可配置的默认名。
--   * 去掉 detect_task —— 单进程顺序推理，没有并发任务队列，
--     「历史任务」直接按 image_record 列表呈现。
--   * 保留 defect_change_log —— 人工复核的审计链要能导出。
--   * 去掉 MinIO —— 原图与展示图都存本地 data/ 目录，库里只记相对路径。

PRAGMA foreign_keys = ON;

-- ============================================================
-- 缺陷类别（必须与模型 CLASS_NAMES 逐字一致）
-- ============================================================
CREATE TABLE IF NOT EXISTS defect_class (
    class_id        INTEGER PRIMARY KEY AUTOINCREMENT,
    model_label     INTEGER NOT NULL UNIQUE,     -- 0-based，对应权重 CLASS_NAMES 下标
    name            TEXT    NOT NULL UNIQUE,     -- ★必须与权重 class_names 逐字一致
    code            TEXT,
    category        TEXT,                       -- crack / volumetric / planar
    shape_type      TEXT    DEFAULT 'AREA',      -- POINT 点状 / LINE 线状 / AREA 面积状
    severity_default INTEGER,                    -- 缺省严重度 1-4
    severity_standard TEXT,
    description     TEXT,
    enabled         INTEGER NOT NULL DEFAULT 1
);

-- ============================================================
-- 行业标准
-- ============================================================
CREATE TABLE IF NOT EXISTS industry_standard (
    id                  INTEGER PRIMARY KEY AUTOINCREMENT,
    standard_no         TEXT    NOT NULL UNIQUE,
    standard_name       TEXT    NOT NULL,
    replace_standard_no TEXT,
    adoption_no         TEXT,
    publisher           TEXT,
    approval_date       TEXT,
    implementation_date TEXT,
    enabled             INTEGER NOT NULL DEFAULT 1
);

-- ============================================================
-- 评定设置（合格判据的来源）
-- ============================================================
CREATE TABLE IF NOT EXISTS evaluation_settings (
    id                 INTEGER PRIMARY KEY AUTOINCREMENT,
    evaluation_level   TEXT,          -- Ⅰ级 / Ⅱ级 / Ⅲ级
    exposure_method    TEXT,          -- 单壁单影 / 双壁单影 / 双壁双影
    workpiece_type     TEXT,          -- 管道环焊缝
    pipe_diameter_min  REAL,
    pipe_diameter_max  REAL,
    wall_thickness_min REAL,
    wall_thickness_max REAL,
    material           TEXT,
    standard_no        TEXT,
    acceptance_criteria TEXT,         -- JSON，见 core/rules.py
    is_active          INTEGER NOT NULL DEFAULT 1
);

-- ============================================================
-- 评定规则：把「多大算超标」显式化
-- 服务端有这张表但没有任何代码读它（只有 POJO 注释），
-- 单机版把它真正接上：见 core/rules.py
-- ============================================================
CREATE TABLE IF NOT EXISTS evaluation_rule (
    rule_id        INTEGER PRIMARY KEY AUTOINCREMENT,
    settings_id    INTEGER NOT NULL REFERENCES evaluation_settings(id) ON DELETE CASCADE,
    class_id       INTEGER REFERENCES defect_class(class_id) ON DELETE CASCADE,  -- NULL = 适用于全部
    metric         TEXT    NOT NULL,   -- length / area / height / width / count
    operator       TEXT    NOT NULL,   -- > / >= / < / <=
    threshold      REAL    NOT NULL,
    severity_level INTEGER,            -- 命中后的严重度 1-4
    is_over_limit  INTEGER NOT NULL DEFAULT 0,
    remark         TEXT
);
CREATE INDEX IF NOT EXISTS idx_rule_settings ON evaluation_rule(settings_id);

-- ============================================================
-- 模型注册表
-- ============================================================
CREATE TABLE IF NOT EXISTS model_registry (
    model_id        INTEGER PRIMARY KEY AUTOINCREMENT,
    model_name      TEXT    NOT NULL,
    version         TEXT    NOT NULL DEFAULT '1.0.0',
    algorithm       TEXT    NOT NULL DEFAULT 'Faster R-CNN',
    backbone        TEXT,
    onnx_path       TEXT,             -- 相对 models/ 的路径，或绝对路径
    class_names     TEXT,             -- JSON 数组，加载时与 defect_class 交叉校验
    conf_default    REAL    NOT NULL DEFAULT 0.25,
    iou_default     REAL    NOT NULL DEFAULT 0.45,
    score_thresh    REAL    NOT NULL DEFAULT 0.001,
    detections_per_image INTEGER NOT NULL DEFAULT 100,
    mAP             REAL,
    deployment_status TEXT  NOT NULL DEFAULT 'deployed',
    is_active       INTEGER NOT NULL DEFAULT 0,   -- 全局只能有一个为 1
    remark          TEXT,
    UNIQUE(model_name, version)
);

-- ============================================================
-- 影像记录
-- ============================================================
CREATE TABLE IF NOT EXISTS image_record (
    image_id       INTEGER PRIMARY KEY AUTOINCREMENT,
    image_no       TEXT    UNIQUE,               -- IMG + 时间戳
    file_name      TEXT    NOT NULL,
    file_path      TEXT    NOT NULL,              -- 原图，相对 data/images/
    preview_path   TEXT,                          -- 展示图，相对 data/previews/
    file_format    TEXT,                          -- DICOM / TIFF / BMP / IMAGE
    file_size      INTEGER,
    width          INTEGER,                       -- ★展示图坐标系的宽
    height         INTEGER,
    resolution     TEXT,
    pixel_size_mm  REAL,                          -- 像质计标定：1 px = ? mm
    image_type     TEXT,                          -- X-RAY / DR
    source_type    TEXT,                          -- 人工上传 / 数据集 / 现场采集 / 扫描设备
    detect_status  TEXT    NOT NULL DEFAULT 'pending',
    quality_grade  TEXT,                          -- 合格 / 返修 / 报废 / 待定
    defect_count   INTEGER NOT NULL DEFAULT 0,
    model_id       INTEGER REFERENCES model_registry(model_id) ON DELETE SET NULL,
    model_version  TEXT,
    conf_threshold REAL,
    standard_no    TEXT,
    settings_id    INTEGER REFERENCES evaluation_settings(id) ON DELETE SET NULL,
    metadata       TEXT,                          -- JSON: {fileType, tags:[...]}
    inference_ms   REAL,
    operator       TEXT,                          -- 默认操作人（设置里配）
    inspector      TEXT,
    remark         TEXT,
    created_at     TEXT    NOT NULL DEFAULT (datetime('now','localtime')),
    reviewed_at    TEXT,
    deleted_at     TEXT                           -- 软删
);
CREATE INDEX IF NOT EXISTS idx_image_status  ON image_record(detect_status);
CREATE INDEX IF NOT EXISTS idx_image_created ON image_record(created_at DESC);
CREATE INDEX IF NOT EXISTS idx_image_deleted ON image_record(deleted_at);

-- ============================================================
-- 缺陷结果
-- ============================================================
CREATE TABLE IF NOT EXISTS defect_result (
    result_id      INTEGER PRIMARY KEY AUTOINCREMENT,
    image_id       INTEGER NOT NULL REFERENCES image_record(image_id) ON DELETE CASCADE,
    class_id       INTEGER REFERENCES defect_class(class_id) ON DELETE SET NULL,
    class_name     TEXT    NOT NULL,              -- ★模型类别名快照
    confidence     REAL,
    x_min          REAL    NOT NULL,
    y_min          REAL    NOT NULL,
    x_max          REAL    NOT NULL,
    y_max          REAL    NOT NULL,
    defect_area    REAL,                          -- px²
    width_mm       REAL,
    height_mm      REAL,
    area_mm2       REAL,
    length_mm      REAL,
    severity_level INTEGER,                       -- 1-4，未定级为 NULL
    is_over_limit  INTEGER,                       -- 三态：1 合格 / 0 超标 / NULL 未定级
    source         TEXT    NOT NULL DEFAULT 'AI',     -- AI / MANUAL / REVIEW
    status         TEXT    NOT NULL DEFAULT 'ACTIVE', -- ACTIVE / DELETED
    action_type    TEXT,                          -- MODIFY / DELETE / RESTORE
    comment        TEXT,
    model_id       INTEGER,
    model_version  TEXT,
    conf_threshold REAL,
    inference_ms   REAL,
    created_at     TEXT    NOT NULL DEFAULT (datetime('now','localtime')),
    reviewed_by    TEXT,
    reviewed_at    TEXT
);
CREATE INDEX IF NOT EXISTS idx_defect_image  ON defect_result(image_id);
CREATE INDEX IF NOT EXISTS idx_defect_status ON defect_result(image_id, status);

-- ============================================================
-- 复核变更历史（append-only）
-- 服务端靠 MySQL 触发器阻断 UPDATE/DELETE；SQLite 同样有触发器。
-- ============================================================
CREATE TABLE IF NOT EXISTS defect_change_log (
    log_id      INTEGER PRIMARY KEY AUTOINCREMENT,
    result_id   INTEGER NOT NULL,
    image_id    INTEGER NOT NULL,
    change_type TEXT    NOT NULL,   -- ADD / DELETE / RESTORE / CLASS / LEVEL / BOUND / NOTE
    before_json TEXT,
    after_json  TEXT,
    operator    TEXT,
    reason      TEXT,
    created_at  TEXT    NOT NULL DEFAULT (datetime('now','localtime'))
);
CREATE INDEX IF NOT EXISTS idx_log_result ON defect_change_log(result_id);
CREATE INDEX IF NOT EXISTS idx_log_image  ON defect_change_log(image_id);

CREATE TRIGGER IF NOT EXISTS trg_change_log_no_update
BEFORE UPDATE ON defect_change_log
BEGIN
    SELECT RAISE(ABORT, 'defect_change_log 是只追加表，禁止修改');
END;

CREATE TRIGGER IF NOT EXISTS trg_change_log_no_delete
BEFORE DELETE ON defect_change_log
BEGIN
    SELECT RAISE(ABORT, 'defect_change_log 是只追加表，禁止删除');
END;

-- ============================================================
-- 区域标注（焊缝区 / 有效区 / 像质计）
-- ============================================================
CREATE TABLE IF NOT EXISTS weld_region (
    region_id      INTEGER PRIMARY KEY AUTOINCREMENT,
    image_id       INTEGER NOT NULL REFERENCES image_record(image_id) ON DELETE CASCADE,
    region_type    TEXT    NOT NULL,   -- WELD / ROI / IQI
    x_min          REAL    NOT NULL,
    y_min          REAL    NOT NULL,
    x_max          REAL    NOT NULL,
    y_max          REAL    NOT NULL,
    iqi_spacing_mm REAL,                -- 像质计：物理间距
    iqi_pixels     INTEGER,             -- 像质计：对应像素数
    created_at     TEXT    NOT NULL DEFAULT (datetime('now','localtime'))
);
CREATE INDEX IF NOT EXISTS idx_region_image ON weld_region(image_id);

-- ============================================================
-- 测量记录
-- ============================================================
CREATE TABLE IF NOT EXISTS measurement (
    measure_id     INTEGER PRIMARY KEY AUTOINCREMENT,
    image_id       INTEGER NOT NULL REFERENCES image_record(image_id) ON DELETE CASCADE,
    measure_type   TEXT    NOT NULL,   -- LENGTH / ANGLE / RECT / SCALE
    x_min          REAL    NOT NULL,
    y_min          REAL    NOT NULL,
    x_max          REAL    NOT NULL,
    y_max          REAL    NOT NULL,
    pixel_length   REAL,
    real_length_mm REAL,
    real_area_mm2  REAL,
    angle_deg      REAL,
    remark         TEXT,
    created_at     TEXT    NOT NULL DEFAULT (datetime('now','localtime'))
);
CREATE INDEX IF NOT EXISTS idx_measure_image ON measurement(image_id);

-- ============================================================
-- 应用设置（键值对，参数都在设置页里改）
-- ============================================================
CREATE TABLE IF NOT EXISTS app_setting (
    key        TEXT PRIMARY KEY,
    value      TEXT,
    updated_at TEXT NOT NULL DEFAULT (datetime('now','localtime'))
);
