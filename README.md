# 焊缝智能评片系统（单机版）

C++17 / Qt 6 Widgets 桌面应用：**ONNX 缺陷检测 + 人工复核 + 评定留痕**。

影像来源是工业射线（DR/CR）底片。系统先跑一次 AI 检测把可疑缺陷框出来，
复核员再在这个结果上做人工评定 —— 改类别与等级、拖框校正位置、补录漏检、
填评片结论，所有改动都写进审计链。

| 文档 | 用途 |
|---|---|
| 本文件 | 上手、构建、验证、目录与约束 |
| [`待完善清单.md`](待完善清单.md) | **未做的事**、已知限制、下一步优先级 |
| [`CHANGELOG.md`](CHANGELOG.md) | 每一项改动的原因与踩过的坑 |
| [`工业DR评片软件_C++Qt6_开发Prompt.md`](docs/工业DR评片软件_C++Qt6_开发Prompt.md) | 原始需求（部分条目已按实际使用裁剪，差异记在 CHANGELOG） |
| [`RELEASING.md`](RELEASING.md) | 版本号与发布规范：一版两包，tag 不带平台后缀 |

---

## 一、开发构建

依赖：CMake ≥ 3.20、支持 C++17 的编译器、Qt 6.5+、ONNX Runtime、
GDCM（压缩 DICOM）、libtiff。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
./build/weldinspector              # 启动
./build/weldinspector --selftest   # 环境自检（不建窗口）
./build/weldinspector --version
```

一行脚本（配置 + 编译 + 提示）：

```bash
scripts/build.sh
```

### 测试

```bash
ctest --test-dir build --output-on-failure
```

| 测试 | 覆盖 |
|---|---|
| `core` | 判据 / 预处理 / 日志解析 / 路径 |
| `dr_core` | LUT / 几何换算 / 黑度 / 影像统计 |
| `dr_gui` | 主题、画布坐标换算、叠加框对齐、16bit 抬升、**框的拖动与缩放**、**像素间距拉线标定**、**13 个工具栏图标** |
| `review_document` | **评定文档 save→load 逐字段相等**、容错加载、仍是合法 labelme |
| `review_page` | 工具栏在布局里且可见、**两栏顺序**、**导航语义**、**导出只有一个入口** |
| `tools` | 工具分发、导出器（LUT / 16bit / 回读闭环）、**快捷键自定义** |
| `encoding` | 拦住 `QString::fromLatin1(<含中文>)` 造成的界面乱码 |
| `smoke` | 端到端；「人工复核叠加框 ↔ DB 缺陷 1:1」「预览图不得缩放」两条不变量 |

> 测试会把界面截图写到**当前工作目录**（`review_page*.png` / `canvas_handles*.png`），
> 用途是人工核对，已加入 `.gitignore`。

---

## 二、打包

### Linux：自包含绿色 tar.gz

```bash
scripts/package-linux-docker.sh          # 在容器里构建，产物可跨发行版
# 产物：build/linux-package-out/WeldInspector-<版本>-linux-<架构>.tar.gz
```

**目标系统**：CentOS/Rocky 8+、Ubuntu 20.04+、UOS 20 / Deepin 20（同为
glibc 2.28 世代）。构建基座用 **Rocky Linux 8**，与最老的目标对齐。

产物有两道**互相独立**的运行时门槛，打包末尾由
`scripts/check-glibc-baseline.sh` 逐个 ELF 核查，超线即失败：

| 门槛 | 上限 | 为什么 |
|---|---|---|
| glibc | 2.28 | 目标系统的 glibc；基座不对就 `GLIBC_2.29 not found` |
| libstdc++ | GLIBCXX 3.4.25 / CXXABI 1.3.11 | el8 世代 libstdc++ 的极限；发行版 libgdcm 是 GCC 9+ 编的，所以 GDCM 必须**源码构建** |

验证：`scripts/verify-linux-package.sh <tar.gz>`（用 `WELD_VERIFY_IMAGE` 换目标镜像，
支持 apt / dnf 两种包管理器）。已在 Rockylinux 8、Ubuntu 20.04 / 22.04 上通过。

### Windows：NSIS 安装包 + 绿色 ZIP

```powershell
scripts/build-windows.ps1
# 产物：build/windows/dist/WeldInspector-<版本>-win64.exe / .zip
```

> 版本号、tag、Release 名称与产物命名的**统一口径**见
> [`RELEASING.md`](RELEASING.md)：一个版本号对应两端产物
> （`WeldInspector-<版本>-win64` / `WeldInspector-<版本>-linux-<架构>`）。

---

## 三、模型文件（Faster R-CNN 和 AA-CLIP）

将 ONNX 和同名 JSON 放在一起，在模型管理中选择 ONNX。程序优先读取同名 JSON，缺失时尝试同目录的 `metadata.json`。

### 全图焊缝定位

在模型管理中分别导入 `weld_obb.onnx` 和缺陷检测模型，各自配套同名 JSON。
定位模型单独保存，不占用当前缺陷模型的位置。检测全图时勾选“先定位焊缝”，
程序根据旋转框去重、逐条裁正焊缝，再把各条焊缝的缺陷框映射回原图。
未定位到焊缝时提示失败，需人工复核。输入已裁好的焊缝图时取消勾选。
命令行检测会自动使用已安装的定位模型，传入 `--cropped` 可跳过定位。

### Faster R-CNN

JSON 中设定 `"model_type": "faster_rcnn"`，`class_names` 按标签从 1 开始排列，不含背景。
输入为动态高宽的 `images: float32[1,3,H,W]`，可附带整型 `img_h` 和 `img_w`。
输出为 `boxes[N,4]`、`labels[N]` 和 `scores[N]`。默认置信度阈值为 0.5，可用命令行 `--detect-conf` 指定。

### AA-CLIP

输入 `images: float32[1,3,336,336]`，输出
`anomaly_score: [1]` 和 `anomaly_map: [1,336,336]`。旧的 boxes/labels/scores
检测模型不再支持。

在设置页导入 `.onnx`，同时保留导出目录中的 `metadata.json`，或将元数据命名为
与 ONNX 同名的 `.json`。导入时验证图、预处理参数和阈值，再保存同名元数据并激活。
已有 `models/aa_clip_best.onnx` + `models/metadata.json` 可直接加载，无需重导出。

程序按训练配置对**裁剪后的焊缝图像**进行等比 bicubic 缩放、居中补边和 CLIP
标准化。`tiles` 模型采用短边大小的方形窗口和 25% 重叠；亮度标准化在分块前
完成。新元数据可用 `preprocessing.intensity_normalization` 指定 `none` 或
`full_weld_p1_p99`；兼容本次旧导出中 `training_config.data_root` 的
`weld_shared_p1p99_` 标记。p1/p99 模型要求输入灰度焊缝图像；这不包含整张射线
底片的自动焊缝提取。

图像阈值读取 `image_threshold`，设置页显示该值；CLI 可用 `--detect-conf` 临时覆盖。
`pixel_threshold` 非空时，每个窗口先去除补边，将浮点热力图按双线性插值
（`align_corners=false`）回映到原图像素；重叠区域取所有覆盖窗口的平均值，
包括图像分数较低的窗口。整图图像分数取窗口最大值，通过图像阈值后，对融合图
统一按像素阈值做 8 连通区域提取。跨窗口的连通区域只生成一个原图坐标框，
框分数为区域热力图峰值；它与图像筛选分数不同。没有擅自加面积过滤或形态学扩张。

若 `pixel_threshold` 为 `null`，仅显示异常窗口为“异常（待定位）”，不将窗口尺寸用于自动质量评级；
此时重叠窗口会分别显示，不能把窗口数量当作真实缺陷数量。复核完成定位、修正类别后再评定。
像素阈值在窗口级验证集上校准；融合后的整焊缝定位效果需要另行验证，不能直接套用窗口级指标。
这些分数是异常分数，不是经过概率校准的缺陷置信度；AA-CLIP 不直接区分气孔、裂纹等类型。

```bash
./build/weldinspector --install-model /path/to/aa_clip_best.onnx
./build/weldinspector --detect /path/to/weld.png --model /path/to/aa_clip_best.onnx --output /path/to/result.txt
```

模型不进版本库。模型文件放在数据目录 `models/`，或通过“设置 → 模型管理”导入。

---

## 四、目录结构

```
src/
├─ app/          配置、日志、路径、界面偏好
├─ core/         与 UI 无关的纯逻辑（推理、判据、labelme JSON、评定文档）
├─ db/           SQLite：schema、Repository、种子数据
├─ dr/           ★ DR 评片子系统（见第七节）
│   ├─ core/     ImageData / WindowLevelLut / PixelSpacing / Geometry / Densitometer
│   ├─ io/       RawDecoder（16bit 解码）、ImageExporter（导出图片 + JSON）
│   ├─ model/    DefectOverlay（叠加框数据）
│   └─ ui/       Theme / IconFactory / ImageCanvas / PropertyPanel / ToolBarBuilder / 对话框
├─ resources/    schema.sql
└─ ui/           主窗口、页面、复核面板、快捷键注册表
tests/           9 个 ctest 目标
docs/            原始需求 / 开发 Prompt 等参考文档
```

---

## 五、构建环境的版本约束（改代码前请先看）

| 项 | 约束 | 违反的后果 |
|---|---|---|
| GDCM | 代码里有 2.x / 3.x 两套分支 | 只在一侧编译通过 |
| Qt | 6.5+；本机实测 6.11 | `QImage::Format_Grayscale16` 等新 API |
| 编码 | 全 UTF-8 | `tst_encoding` 会红 |

---

## 六、许可证

见 [`LICENSES/`](LICENSES/)。

---

## 七、DR 评片子系统（`src/dr/`）

### 7.1 定位：人工复核，不是独立评片软件

人工复核负责**对 AI 检测结果做人工复核**。影像只能来自已入库的检测结果，
没有「导入图片」「打开文件夹评阅」入口 —— 看新片子走「智能评片」页。

#### 布局：两栏

| | 左（自适应） | 右（~380px） |
|---|---|---|
| | 画布：16bit + W/L + 标尺 + 缺陷叠加框 | 属性面板：缺陷复核 / 评片信息 / 图片工具 / 设置 |

画布在左，读图区从最左边第一栏开始，视线起点与图片左上角对齐。

#### 进入方式（两种）

| 方式 | 行为 |
|---|---|
| 从「智能评片」的检测结果 / 「历史任务」的记录点进来 | 直接载入那张影像 |
| 直接点左侧导航「人工复核」 | 什么都不显示，画布与面板给出「下一步该去哪」的提示 |

⚠️ 人工复核**不自带选片列表**。影像一律由上游页面带进来 —— 页内再放一份列表
等于同一个动作有三个入口，还会一直占着约 300px 把画布挤窄。

### 7.2 工具栏：单行 13 项

图标由 `dr/ui/IconFactory` 程序化绘制（不用 `QStyle::standardIcon`，那是通用
系统图标，会出现「上一页箭头当水平镜像用」这种图标与功能对不上的情况）。

| 分组 | 动作 |
|---|---|
| 看图 | 自适应大小、恢复原图 |
| 调图 | 增加对比度、降低对比度、正负片、左右翻转、逆时针旋转 90°、顺时针旋转 90° |
| 画布操作 | 拖动画布、框选区域、直尺（开关） |
| 导出与元数据 | DICOM 图元数据、另存为 |

### 7.3 缺陷框：拖动与缩放

| 鼠标位置 | 光标 | 效果 |
|---|---|---|
| 框内部 | 四向移动 | 整框平移 |
| 框的 4 个角 | 斜向双向 | 同时改两个方向 |
| 框的 4 条边 | 单向 | 只改那一个方向 |
| 框外空白 | 箭头 | 拖出新的框 |

不必先点选 —— 鼠标直接移上去就能拖、就能抓角。把手尺寸是**屏幕像素**，
不随缩放变。

拖动与缩放在变更历史里记的是**不同**的理由（「校正框位置」/「调整框大小」）：
前者是纠正 AI 的定位，后者往往意味着 AI 只框住了缺陷的一部分。

### 7.4 导入 / 导出

**导入**（`缺陷复核` 页的「导入」按钮）走两条路径：先试完整评定文档，读不到
`shapes` 再退回 labelme 最小集 —— 只用前者读不了外部标注，只用后者会丢掉
自己写出去的表单。

**导出**只有一个入口：`另存为`（工具栏、属性面板、菜单 `Ctrl+E` 都走它），
一次写出**图片（PNG / JPEG / BMP / TIFF）+ 同名标注 JSON**。

- 8bit 输出**必经 LUT** —— 直接取高 8 位的话导出的图与屏幕看到的不是一张图，
  而用户是照着屏幕判读的；
- TIFF 走 16bit 归档路径（逐点等值，不做 VOI 归一化）；
- 原图还在用压缩预览占位时**拒绝导出**，宁可拒绝也不给一张与标注对不上的图。

### 7.5 与推理链路的分工

| 路径 | 实现 | 像素 | 变换 | 用途 |
|---|---|---|---|---|
| 推理 | `core/decode.cpp` | 8bit RGB | modality LUT + VOI 归一化 + 反相 | 送 ONNX 检测缺陷 |
| 复核 | `dr/io/RawDecoder.cpp` | **16bit 原始灰度** | 只做 modality LUT | 窗宽窗位 / 几何测量 |

推理路径的 VOI 归一化是**模型契约**（模型就是在这套预处理上训的），一个字都
不能改。复核路径必须拿原值 —— 归一化之后 16bit 的高灰度区分辨率就没了。

人工复核采用**两段式加载**：先用库里的预览 JPEG 占位（几十毫秒出首屏），后台解
原图 16bit，完成后替换。

### 7.6 分层铁律

```
src/dr/core/  与 src/dr/io/   不得 #include <QtWidgets>
src/dr/ui/                    不得直接调 GDCM / DCMTK（解码一律经 dr/io/RawDecoder）
src/dr/                       不得依赖 Repository（DB 逻辑全在 src/ui/review/）
```

三条都在 CI 里靠 grep 守着。加文件前先想清楚它属于哪一层。

### 7.7 界面语言

界面**仅中文**。早先做过一版多语言（`tr()` + `.ts/.qm` + 设置页语言下拉），
已整体移除：工业单机场景用不到，维护翻译反而是负担。文案直接写成中文
（`QStringLiteral` / 裸字面量），没有翻译文件、也没有切换入口。

### 7.8 快捷键

「设置」页 →「快捷键」分组可直接录制。`Esc`、空格、方向键、`Tab`、回车被保留为
系统退路，不可改动。两处冲突会标红并说明和谁撞了 —— Qt 对同键多动作不报错，
只是其中一个永远不触发。

自定义值存在 `QSettings` 的 `shortcuts/<动作 id>` 下；id 是稳定的 ASCII
（`QAction::objectName`），**不是**界面文字，所以改文案不会让设置失效。

### 7.9 强制约定（踩过坑的）

| 约定 | 原因 |
|---|---|
| 缺陷的**增删改一律走 `Repository`** | 只有它会往 `defect_change_log` 追加审计记录（该表有触发器只允许 INSERT） |
| 几何数据一律存**原始图像坐标** | DB / JSON 里存视图坐标，翻转或旋转一次就全对不上 |
| 枚举值落库用**稳定值**，界面单独映射显示名 | 直接拿显示文案落库，改一次文案历史数据就分成两套（见 `DefectPanel::gradeDisplayName`） |
| 预览图**绝不缩放** | 必须与原图像素尺寸一致，否则叠加框整体错位 |
| 提示语**不写死方位** | 布局调整后「请从左栏…」会变成误导 |
