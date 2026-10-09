# 工业 DR 评片软件（C++ / Qt 6）开发 Prompt

> 用法：把下面 `===== PROMPT 开始 =====` 到 `===== PROMPT 结束 =====` 之间的内容整体复制，作为首轮需求发给编码 AI（Claude Code / Cursor / CodeBuddy 等）。
> 若项目较大，可按「里程碑」拆成多轮，每轮只喂一个 M 阶段，并要求它先输出设计再写代码。

---

===== PROMPT 开始 =====

# 角色

你是一名资深 C++ / Qt 桌面应用架构师，主导过工业无损检测（NDT）影像类客户端开发。你的代码要能直接编译运行，不要伪代码，不要"此处省略"。

# 任务

从零用 **C++ + Qt 6** 复刻一款 **工业射线检测（DR/CR）评片软件**（原软件标题栏为「工具机操作软件 V1.0」，界面为繁体中文深色主题）。

其原始原型是 Python + PyQt 的 labelme 风格的标注工具，本次要求：**沿用 labelme 的架构思想（Canvas / Shape / Tool / JSON 序列化的四层模型），用现代 C++ 重写为原生桌面应用**，并叠加工业评片特有的功能（窗宽窗位、电子黑度计、像素间距校准、评定框、DICONDE 解析、评片说明表单）。

# 一、技术栈（硬性约束）

| 项 | 选型 |
|---|---|
| 语言 | C++17（可用到 C++20 的 `std::span` / `std::format` 可选） |
| 框架 | Qt 6.5+ **Widgets**（不要用 QML / Quick） |
| 模块 | Qt::Core Gui Widgets Svg Concurrent OpenGLWidgets（可选） |
| 构建 | CMake ≥ 3.20，独立 target，`CMAKE_AUTOMOC/AUTORCC/AUTOUIC ON` |
| 依赖管理 | vcpkg manifest（`vcpkg.json`）优先，退化方案 FetchContent |
| DICOM/DICONDE | DCMTK ≥ 3.6.7（DcmFileFormat / DcmDataset / DcmElement） |
| 图像算法 | 优先纯 Qt + SIMD 手写，必要时才引 OpenCV 4.x（可选依赖） |
| JSON | nlohmann/json（标注文件读写） |
| 日志 | spdlog 或 qInstallMessageHandler 统一日志 |
| 测试 | QtTest 或 Catch2，至少覆盖 序列化 / LUT / 几何换算 三块 |
| 平台 | 主目标 Windows 10/11 + MSVC，代码须能在 Linux + GCC 下编译 |
| 编码 | 全 UTF-8；源码文件带 BOM 以兼容 MSVC；字符串统一用 `QString` + `tr()` |

# 二、工程结构

```
DrReviewer/
├─ CMakeLists.txt
├─ vcpkg.json
├─ app/
│   ├─ main.cpp
│   ├─ MainWindow.{h,cpp}          # 三栏主窗口 + 工具栏 + 状态栏
│   └─ Theme.{h,cpp}               # 深色主题 QPalette + QSS
├─ core/                            # 与 UI 无关的纯逻辑，必须可单测
│   ├─ ImageData.{h,cpp}            # 16bit 灰度位深容器、像素间距、元数据
│   ├─ WindowLevelLut.{h,cpp}       # 窗宽窗位 → 65536 项 LUT
│   ├─ Densitometer.{h,cpp}         # 电子黑度计换算
│   ├─ PixelSpacing.{h,cpp}         # 像素间距校准
│   └─ Geometry.{h,cpp}             # 视图<->图像坐标变换、长度/面积换算
├─ io/
│   ├─ DicomLoader.{h,cpp}          # DCMTK 封装，返回 ImageData + Tag 树
│   ├─ TagModel.{h,cpp}             # DICOM Tag 的 QAbstractItemModel
│   ├─ ReviewFile.{h,cpp}           # 评定 JSON 的读写（labelme label_file 的 C++ 对应物）
│   └─ ImageExporter.{h,cpp}        # 另存为 PNG/TIFF/BMP、导出带标注的留痕图
├─ model/
│   ├─ Shape.{h,cpp}                # 标注基类（labelme Shape 的 C++ 对应物）
│   ├─ Shapes/{RectShape,CircleShape,LineShape,PointShape,PolygonShape,GridShape}.{h,cpp}
│   ├─ ReviewRecord.{h,cpp}         # 评片说明表单的数据结构
│   └─ ReviewProject.{h,cpp}        # 一次评片任务的聚合根（图 + 标注 + 表单）
├─ ui/
│   ├─ ImageCanvas.{h,cpp}          # 继承 QGraphicsView 的核心画布
│   ├─ canvas/CanvasItem*.{h,cpp}   # 各类标注的 QGraphicsItem 渲染器
│   ├─ FileTreePanel.{h,cpp}        # 左侧文件树 + 搜索 + 缩略图
│   ├─ PropertyPanel.{h,cpp}        # 右侧「评片信息 / 图片工具 / 设置」三页签
│   ├─ ReviewDialog.{h,cpp}         # 「评片说明」模态对话框
│   ├─ TagViewerDialog.{h,cpp}      # DICOM Tag 信息窗口
│   └─ ToolBarBuilder.{h,cpp}       # 两行工具栏装配
└─ tools/                            # 工具系统（见第四节）
    ├─ ToolBase.{h,cpp}
    ├─ ToolManager.{h,cpp}
    └─ *Tool.{h,cpp}
```

**分层铁律**：`core/` 与 `io/` 不得 `#include <QtWidgets>`；`ui/` 不得直接调 DCMTK API。

# 三、界面规格（按截图 1:1 复刻）

## 3.1 主窗口骨架

```
┌──────────────────────────────────────────────────────────────┐
│ 标题栏：工具机操作软件 V1.0                                     │
├──────────────────────────────────────────────────────────────┤
│ 第 1 行工具栏：27 个动作（视图 / 显示类）                        │
│ 第 2 行工具栏：18 个动作（工具 / 标注类）                        │
├───────────────┬──────────────────────────────┬───────────────┤
│ 文件面板(左)   │        图像画布(中)            │ 属性面板(右)   │
│ 约 300px      │        自适应拉伸              │  约 320px     │
├───────────────┴──────────────────────────────┴───────────────┤
│ 状态栏：左「文件名」 中「W:255 L:128 S:2.88」 右「中文/EN 时间」│
└──────────────────────────────────────────────────────────────┘
```

## 3.2 左侧文件面板

- 顶部：当前文件名标签（长名省略号 + Tooltip 显示全路径）+「全部」按钮。
- 搜索框（带放大镜图标），实时过滤文件名。
- 目录节点：「DCM(283)」，括号内为该目录下可识别文件总数，需异步统计。
- 文件列表：`QListView` + 自定义 `QAbstractListModel`（**不要用 QFileSystemModel 直接挂上去**，283 张 DICOM 目录会卡）。文件名样例：`458_A13_A_RI_8-01.dcm`。
- **懒加载 + 异步缩略图**：`QThreadPool` + `QFutureWatcher`，只为可见项生成缩略图，滚动时取消过期任务；未生成前显示占位图标。
- 右键菜单：打开、打开所在文件夹、另存为、复制文件名、删除评定记录。

## 3.3 中央画布

- `ImageCanvas : QGraphicsView`，`QGraphicsScene` 内分三层 Z 值：底图(0) → 标尺/评定框(10) → 标注(20) → 十字光标(30)。
- 背景纯黑 `#000000`；图像按「自适应宽度」或「自适应窗口」初始显示，`QGraphicsView` 的 `setTransformationAnchor` 用鼠标位置锚点。
- 十字光标：随鼠标移动的细线（1px，`#7F7F7F`，可开关），截图中显示为居中的「+」。
- 图像信息叠加：左上角半透明黑底白字，显示 `W:{ww} L:{wl} S:{zoom:.2f}`，与状态栏同步。
- 支持 16bit 灰度（截图中 `W:55535 L:32768` 为 16bit 值域），显示前经 LUT 映射到 8bit。

## 3.4 右侧属性面板（QTabWidget，3 页签）

1. **评片信息**
   - 「标准」`QComboBox`（候选值从配置文件读取，如 NB/T 47013.2、GB/T 3323.1、ASME V、ISO 17636-2、JB/T 4730）。
   - 「结论」`QRadioButton` 组：合格 / 不合格。
   - 下方两个计数区（截图显示 `1` 与 `0`）：分别统计本图缺陷标记数与不合项数，实时刷新。
2. **图片工具**：图像尺寸、位深、像素间距、当前 W/L、黑度读数、标注列表（可点击定位、可改标签）。
3. **设置**：主题（深/浅）、语言（繁中/简中/EN）、默认像素间距、是否显示十字光标、是否同步标尺、快捷键查看与自定义、配置文件路径。

## 3.5 底部状态栏

`文件名` | `W:{ww} L:{wl} S:{zoom:.2f}` | 右端 `中文/EN` 切换 + 系统时间（每秒刷新）。

## 3.6 「评片说明」对话框（严格按截图）

- 模态、居中、可拖拽、深色皮肤、无边框阴影可选；标题「评片说明」+ 右上关闭「×」。
- 表单采用 `QFormLayout`，label **右对齐**，控件左对齐，行距宽松（约 40px 行高）。
- 字段（顺序不可变）：

| 字段 | 控件 | 说明 |
|---|---|---|
| 评片标准 | QComboBox（可编辑） | 与右侧面板「标准」双向绑定 |
| 定位 | QLineEdit + QDoubleValidator | 整数编号，如 `74.99` |
| 定性 | QComboBox | 缺陷性质：裂纹/未熔合/未焊透/气孔/夹渣/条形缺陷/未检出缺陷/无法评定 |
| 定量 | QHBoxLayout：参数 QComboBox + 测量值 QLineEdit + 单位 QComboBox | 三者联合成一行；参数如「孔径/长度/宽度/面积/黑度」，单位如 mm/cm/px |
| 质量评级 | QComboBox | I / II / III / IV 级 |
| 备注选项 | QComboBox | 预置短语，如「需复检」「超标」「合格范围内」 |
| 备注 | QLineEdit | 自由文本 |

- 底部右侧按钮：`取消`（次要样式）+ `保存`（主色 `#2563EB` 实心，白字）。
- 支持在同一图像上挂多条评定记录；每条记录与画布上的标注框通过 ID 关联。

# 四、工具栏功能清单（按手写稿逐项落地，不可遗漏）

## 4.1 第一行 — 视图与显示类（27 项，从左到右）

| # | in 中文名 | 功能定义 | 快捷键 |
|---|---|---|---|
| 1 | 显示全图 | 图像按窗口大小自适应（Fit in View），保留宽高比 | `Ctrl+0` |
| 2 | 还原 | 重置缩放=1.0、重置平移、重置旋转与镜像、重置 W/L 为默认值 | `Ctrl+R` |
| 3 | 放大 | 以画布中心为锚点缩放 ×1.25 | `Ctrl+=` |
| 4 | 缩小 | 以画布中心为锚点缩放 ÷1.25 | `Ctrl+-` |
| 5 | 图像缩放 | 弹出百分比输入 / 下拉（10%–800%），精确设置缩放 | `Ctrl+Shift+Z` |
| 6 | 底片尺寸 | 按「底片物理尺寸」以 1:1 物理比例显示（需像素间距已校准） | — |
| 7 | 自适应宽度 | 图像宽度铺满画布宽度，高度可滚动 | `Ctrl+W` 冲突则改 `Ctrl+Shift+W` |
| 8 | 增加对比度 | 窗宽 W 减小（如 ×0.9），下限 1 | — |
| 9 | 降低对比度 | 窗宽 W 增大（如 ×1.1），上限 65535 | — |
| 10 | 增加亮度 | 窗位 L 增大（+ W×0.05），上限 65535 | — |
| 11 | 降低亮度 | 窗位 L 减小（− W×0.05），下限 0 | — |
| 12 | 水平镜像 | 水平翻转；标注坐标同步镜像，可撤销 | `H` |
| 13 | 垂直镜像 | 垂直翻转；标注坐标同步镜像，可撤销 | `V` |
| 14 | 正片 | 反相显示（负片 ⇄ 正片）；只影响渲染 LUT，不改原始数据 | `I` |
| 15 | 逆时针旋转 90° | 每次 −90°，累计为 90 的倍数 | `L` |
| 16 | 顺时针旋转 90° | 每次 +90°，累计为 90 的倍数 | `R` |
| 17 | 游标初级 | 光标样式方案 1：细十字（全屏贯通） | `1` |
| 18 | 游标中级 | 光标样式方案 2：粗十字 + 中心断口 | `2` |
| 19 | 游标高级 | 光标样式方案 3：十字 + 实时灰度/黑度读数气泡 | `3` |
| 20 | DICOM Tag 信息 | 打开 Tag 查看器，树形展示 (Group,Element)/VR/Name/Value，支持搜索与复制 | `Ctrl+T` |
| 21 | 像素间距校正 | 在图上拉一条已知长度的参考线，输入实际 mm 值，反算 mm/pixel 并保存到项目 | `Ctrl+P` |
| 22 | 同步标尺 | 画布边缘显示 mm 刻度尺，随缩放实时重算刻度密度；与像素间距联动开关 | `Ctrl+M` |
| 23 | 载入评定信息 | 从同名 JSON（或 DICONDE 私有 Tag）恢复标注与评片表单 | `Ctrl+O` |
| 24 | 保存评定 | 保存到同名 `.json`；若已存在则覆盖并提示 | `Ctrl+S` |
| 25 | 另存为 | 选择路径保存评定 JSON，或导出 PNG/TIFF/BMP/带标注留痕图 | `Ctrl+Shift+S` |
| 26 | 撤销 | `QUndoStack::undo()` | `Ctrl+Z` |
| 27 | 重复（重做） | `QUndoStack::redo()` | `Ctrl+Y` |

## 4.2 第二行 — 工具与标注类（18 项，从左到右，互斥单选）

| # | 工具名 | 交互定义 | 快捷键 |
|---|---|---|---|
| 1 | 移动 | 拖拽平移画布（空格临时切换也可） | `Space` 或 `Esc` |
| 2 | 窗宽窗位 | 左键横向拖拽改 W、纵向拖拽改 L，实时刷新 LUT；双击恢复默认 | 默认工具 |
| 3 | 局部窗宽窗位 | 先在图上框选矩形 ROI，仅对该 ROI 内像素做自适应 W/L（直方图 1%–99% 截断拉伸） | — |
| 4 | 翻页（上一张/下一张） | 在文件列表中切换图像；有未保存改动时询问 | `PgUp` / `PgDn` |
| 5 | 放大镜 | 鼠标处浮出 3× 圆形/方形放大镜，可调倍率 2×–8× | `M` |
| 6 | 长度 | 两点画线段，实时显示像素长度与 mm 长度（需像素间距） | `D` |
| 7 | 长度标尺 | 固定比例尺参考线，可拖拽，不参与缺陷统计，导出时保留 | — |
| 8 | 圆形标尺 | 拖拽画正圆参考圈，显示直径（px / mm）；按住 Shift 约束正圆 | `C` |
| 9 | 吸管 | 单点取像素灰度值（0–65535），在气泡与状态栏显示 | `P` |
| 10 | 吸管—电子黑度计 | 单点电子黑度测量，读数 = 黑度 D；需先标定空曝基准 | `Shift+D` |
| 11 | 吸管—范围电子黑度计 | 拉矩形 ROI，输出区域内 均值/最大/最小/标准差 黑度 | `Shift+R` |
| 12 | 评定框 | 自由矩形评定框，拖拽绘制，可移动/缩放，绑定一条评片说明 | `B` |
| 13 | 10×10 评定框 | 一键生成 10mm×10mm 网格评定框（网格线 1mm 间隔），随像素间距换算像素尺寸 | `F2` |
| 14 | 10×20 评定框 | 同上，10mm×20mm | — |
| 15 | 10×30 评定框 | 同上，10mm×30mm | `F3` |
| 16 | 未检出缺陷 / 无法评定 | 免绘制的一键标记：在当前光标处落一个预设定性标签的标记框 | — |
| 17 | 橡皮擦 | 点击/框选删除命中的标注（仅缺陷标记，不删标尺） | `E` |
| 18 | 删除全部 | 二次确认对话框后清空当前图所有标注 | `Ctrl+Del` |
| 19 | 删除全部标尺 | 仅清除标尺/参考圈/参考线，保留缺陷标记 | — |

> 说明：第 4 项手写稿辨识不清，按「上下翻页」实现；第 12 项手写首字模糊，按「自由评定框」实现。两处如与你的实际预期不符，按你的定义覆盖。

## 4.3 工具栏实现要求

- 使用 `QToolBar` + `QAction`，`setToolButtonStyle(Qt::ToolButtonIconOnly)`，图标 24×24 SVG（`QIcon` + `qrc`），每个动作必须有 `ToolTip` 与 `StatusTip`。
- 工具类动作放入 `QActionGroup`，`setExclusive(true)`，选中态有明显高亮背景。
- 用 `insertSeparator()` 按语义分组（视图 / 窗宽 / 变换 / 标注 / 编辑），组间竖线分隔。
- 图标资源：`resources/icons/*.svg` + `resources/resources.qrc`；若某图标缺失，用 `QStyle::standardIcon` 兜底并日志告警。

# 五、核心算法与数据定义（实现细节别偷懒）

## 5.1 窗宽窗位（WindowLevelLut）

```cpp
// 预计算 65536 项 LUT，避免逐像素浮点运算
// 输入：原始 16bit 值 v，窗宽 ww，窗位 wl
// 输出：8bit 显示值
double lo = wl - ww / 2.0, hi = wl + ww / 2.0;
uint8_t out = (v <= lo) ? 0
            : (v >= hi) ? 255
            : static_cast<uint8_t>(std::lround((v - lo) / (hi - lo) * 255.0));
```
- 反相（正片）在映射后取 `255 - out`，**不修改 `ImageData`**。
- 拖拽调 W/L 时只重算 LUT + 重绘，禁止重新解码 DICOM，保证 ≥60fps（大图用 `QImage` 原地替换扫描线或直接 `QGraphicsPixmapItem::setPixmap`）。
- 默认 W/L：W = 位深满量程，L = 直方图 2%–98% 分位中值。

## 5.2 电子黑度计（Densitometer）

```
D = log10(I0 / I)
```
- `I0` = 空曝区基准灰度（用户可点「吸管」指定，或读取 DICONDE 中的空曝参考 Tag）。
- 未标定时把当前图像最大值当 `I0` 并给出「未标定」警告。
- 范围测量统计：`mean / max / min / stddev`，全部返回黑度值，保留 2 位小数。
- 结果同时写入状态栏与评片说明的「定量」区。

## 5.3 像素间距与几何换算

- `PixelSpacing`（mm/pixel，支持 X/Y 各一个值）来源优先级：项目文件 > DICONDE Tag > 手动校正 > 默认 1.0。
- 长度 = 像素距离 × 间距；面积 = 像素面积 × 间距²。
- 换算是 `core/Geometry` 的纯函数，必须有单测（含非等比 X/Y 间距、旋转后测量两种情况）。

## 5.4 标注数据模型（labelme Shape 的 C++ 化）

```cpp
enum class ShapeType { Point, Line, Rect, Circle, Polygon, Ruler, Grid };

class Shape {
public:
    virtual ~Shape() = default;
    virtual ShapeType type() const = 0;
    virtual QPainterPath path() const = 0;      // 图像坐标系
    virtual bool contains(const QPointF& p) const = 0;
    virtual void serialize(nlohmann::json& j) const = 0;
    virtual void deserialize(const nlohmann::json& j) = 0;

    int      id;            // 唯一 ID，与评片说明记录绑定
    QString  label;         // 定性
    QString  quality;       // 质量评级
    QString  remark;        // 备注
    bool     visible = true;
    bool     isRuler = false; // 标尺类不参与缺陷统计
    QVector<QPointF> points;  // 图像坐标（不是视图坐标！）
    QColor   color = QColor("#00E5FF");
};
```
- **所有几何数据一律存图像坐标**，渲染时经 `QGraphicsView` 变换，缩放不产生累积误差。
- 每个工具实现为一个 `Shape` 子类 + 一个 `Tool` 子类，新增标注类型只需加两个文件 + 注册一行。

## 5.5 工具系统

```cpp
class ToolBase : public QObject {
    Q_OBJECT
public:
    virtual QString name() const = 0;          // 对应工具栏项
    virtual QIcon   icon() const = 0;
    virtual Qt::CursorShape cursor() const = 0;
    virtual void mousePress  (QMouseEvent*, const QPointF& imgPos) = 0;
    virtual void mouseMove   (QMouseEvent*, const QPointF& imgPos) = 0;
    virtual void mouseRelease(QMouseEvent*, const QPointF& imgPos) = 0;
    virtual void drawPreview (QPainter*, const QPointF& imgPos) {}   // 橡皮筋预览
signals:
    void shapeCreated(Shape*);
    void statusMessage(const QString&);
};
```
- `ToolManager` 单例持有所有工具，负责 `setActiveTool()`、状态栏提示、快捷键分发。
- 画布只做坐标换算与事件转发，业务逻辑全部在工具内，便于单测与后续插件化。

## 5.6 撤销 / 重做

- 统一用 `QUndoStack`，为「新增标注、删除标注、移动/缩放标注、修改评片说明、W/L 变更、旋转镜像」各写一个 `QUndoCommand` 子类。
- 断言：连续 100 次 undo 后，`Shape` 集合与初始状态**逐字段相等**（写成单测）。

## 5.7 持久化（labelme JSON 的 C++ 对应物）

- 命名规则：`458_A13_A_RI_8-01.dcm` → `458_A13_A_RI_8-01.json`（同名同目录，可配置集中存到 `._review/` 下）。
- Schema（`version` 字段必须校验；缺字段要能容错加载并给警告，不能崩）：

```json
{
  "version": "1.0",
  "imagePath": "458_A13_A_RI_8-01.dcm",
  "imageWidth": 2048,
  "imageHeight": 2048,
  "imageBitDepth": 16,
  "pixelSpacing": { "x": 0.2, "y": 0.2, "unit": "mm", "calibrated": true },
  "review": {
    "standard": "NB/T 47013.2-2015",
    "location": "74.99",
    "verdict": "合格",
    "qualityGrade": "II",
    "remarkOption": "需复检",
    "remark": ""
  },
  "shapes": [
    {
      "id": 1,
      "type": "rect",
      "label": "气孔",
      "points": [[512, 640], [680, 800]],
      "quantitative": { "param": "孔径", "value": 1.2, "unit": "mm" },
      "quality": "II",
      "isRuler": false,
      "group_id": null
    }
  ],
  "viewState": { "zoom": 2.88, "windowWidth": 255, "windowLevel": 128,
                 "rotation": 0, "hFlip": false, "vFlip": false, "inverted": false }
}
```
- 同时提供 DICONDE 私有 Tag 写回（可选开关，需在设置中显式开启，并先备份原文件）。

## 5.8 DICONDE 解析

- 用 DCMTK 读 `(0028,0010) Rows`、`(0028,0011) Columns`、`(0028,0100) BitsAllocated`、`(0028,0103) PixelRepresentation`、`(0028,0030) PixelSpacing`、`(0018,1164) ImagerPixelSpacing`。
- `BitsAllocated=16 & PixelRepresentation=0` → 直接构造 `QImage(Format_Grayscale16)`；`=1` → 转 uint16 后偏移。
- 支持传输语法：Implicit/Explicit VR LE、Explicit VR BE、JPEG Lossless；JPEG 2000 走 DCMTK 的解码插件。
- 加载在后台线程，主线程只更新 UI；加载失败要在文件列表中把该项标红并写日志，不能弹一堆模态框。

# 六、性能与稳定性要求

- 单张 4096×4096 / 16bit（约 32MB）图像：打开到首帧 < 1.5s；W/L 拖拽帧率 ≥ 60fps。
- 目录含 283+ 个 DICOM：列表滚动不卡顿，缩略图懒加载，切换图像 < 300ms。
- 缩放时先显示降采样预览，`wheelEvent` 结束后 100ms 触发全分辨率重绘（防抖）。
- 内存：同时缓存图像不超过 5 张（LRU），切换时释放。
- 所有文件 IO 与解码不阻塞主线程；程序退出前 flush 未保存改动并提示。
- 异常处理：DICOM 解码失败、JSON 损坏、路径无权限，都要有明确提示且不崩溃；用 `QException` 或返回 `std::expected` 风格的 Result 类型，**不要吞异常**。

# 七、配置与主题

- 配置文件：`QSettings` + JSON（`config/default.json`），沿用 labelme 的「默认配置 + 用户覆盖」思路。
- 深色主题：主背景 `#1E1E1E`，面板 `#252526`，画布 `#000000`，边框 `#3C3C3C`，文字 `#D4D4D4`，强调色 `#2563EB`，选中态 `#094771`。理由：暗环境读片，避免界面光污染影响缺陷判读。同时提供浅色主题（截图未体现，作为可选项）。
- 所有颜色集中在 `Theme.h` 的常量/`QPalette` 中，禁止在业务代码里写死颜色字面量。

# 八、交付方式与里程碑（每阶段都要可编译、可运行、附 CHANGELOG）

| 阶段 | 内容 | 验收标准 |
|---|---|---|
| **M1 骨架** | CMake 工程、vcpkg 清单、主窗口三栏布局、深色主题、状态栏、空画布 | 能编译出可执行文件，窗口尺寸/配色与截图一致 |
| **M2 显示内核** | `ImageData` + `WindowLevelLut` + `ImageCanvas`：打开 PNG/TIFF/16bit、缩放平移、W/L、旋转镜像、反相、自适应宽度、显示全图 | 用 16bit 图验证 W/L 与 S 读数正确；帧率达标 |
| **M3 DICOM** | DCMTK 集成、DicondeLoader、文件树异步加载与缩略图、Tag 查看器、像素间距校正、同步标尺 | 能打开截图中的 `.dcm` 并显示 `W/L/S` 与 Tag 树 |
| **M4 工具系统** | ToolBase/ToolManager + 第 4.2 节全部 18 项工具 + QUndoStack | 每项工具有单测或可复现的手测步骤 |
| **M5 标注持久化** | Shape 体系、labelme 风格 JSON 读写、另存为、载入评定信息 | round-trip 单测：save→load 后逐字段相等 |
| **M6 评片流程** | 评片说明对话框、右侧属性面板三页签、统计计数、DICONDE 写回（可选）、导出留痕图 | 与截图对话框逐字段比对一致 |
| **M7 打磨** | 快捷键自定义、多语言（繁/简/EN）、设置页、异常兜底、安装包（windeployqt） | 无崩溃；异常路径全部有提示 |

**每阶段输出**：① 该阶段完整源码；② 更新后的 `CMakeLists.txt`；③ 一段「如何构建 + 如何验证」的 README 片段；④ 若与需求有偏差，先列「我的假设」再实现。

# 九、代码规范

- 命名：类 `PascalCase`，成员变量 `m_camelCase`，方法 `camelCase`，常量 `kPascalCase`，文件名与主类同名。
- 一个类一对 `.h/.cpp`；头文件用 `#pragma once`；前向声明优先于 include。
- 禁止裸 `new/delete`：用 `std::unique_ptr` / `QScopedPointer` / Qt 父子对象树。标注对象归 `QGraphicsScene` 或 `ReviewProject` 管理。
- 信号槽统一用**函数指针语法**，禁止字符串版 `SIGNAL()/SLOT()`。
- `core/` 纯逻辑不依赖 UI，可 headless 测试。
- 每个公开函数写 Doxygen 注释（中文），说明参数单位（px / mm / HU / 黑度）。
- 提交粒度：一个功能一次提交，commit message 用 `feat/fix/refactor/docs: 中文说明`。

# 十、明确不做（避免跑偏）

- 不做 QML / Qt Quick 版本，不做 Web 版。
- 不做 AI 自动缺陷识别（后续可插拔，但本期只留接口）。
- 不做 PACS / DICOM 网络传输（C-STORE / C-FIND）。
- 不做 3D 体数据重建与 CT 断层重建。
- 不做用户权限、云端同步、多机协同。

# 十一、开始之前

先输出：
1. 上述结构的最终目录树；
2. `CMakeLists.txt` 与 `vcpkg.json` 的完整内容；
3. M1 的完整代码（可编译运行）；
4. 你对需求中含糊之处的假设清单（尤其工具栏项目名称、图标语义、评片标准候选值）。

然后再进入 M2。每个阶段结束后停下来等我确认，不要一次性把 M2–M7 全写完。

===== PROMPT 结束 =====

---

## 附：截图信息提取对照表（供核对用）

**截图 1（主界面 + 评片说明对话框）**
- 标题：工具机操作软件 V1.0
- 左侧：文件名 `458_A13_A_RI_8-01.dcm`、`DCM(283)`、文件列表（`458_A13_A_RI_8-01.dcm` 等）
- 画布：黑底灰度片 + 中心小方块（评定框）+ 左上 `W:255 L:128 S:2.88`
- 对话框：评片说明 → 评片标准 / 定位 `74.99` / 定性 / 定量（定量参数 + 测量值 + 单位）/ 质量评级 / 备注选项 / 备注；按钮「取消 / 保存」
- 右侧：页签「评片信息 / 图片工具 / 设置」；标准下拉；结论「合格 / 不合格」单选；计数 `1` 与 `0`

**截图 2（手写工具栏清单）**
- 第一行 27 项、第二行 18 项，已在第四节逐项表格化；其中「翻页」「自由评定框」两处字迹不清，已按最合理语义落地

**截图 3（大图查看）**
- 16bit 影像（`W:55535 L:32768 S:3.10`），说明 W/L 必须支持 0–65535 全量程
- 右侧边缘可见竖向标尺/滑动指示条
- 图像内含缺陷/标记文本（`A13`、尺寸串）
