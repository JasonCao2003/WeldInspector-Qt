# 焊缝智能评片系统（单机版）

Qt 6 + ONNX Runtime 的单机焊缝评片工具。仓库同时提供 CLI 与 GUI 两条路径，
它们链接同一份业务内核（`weldcore`），保证行为一致。

---

## 一、开发构建（本机）

```bash
scripts/build.sh          # 配置 + 编译
scripts/build.sh test     # 单元测试 + 端到端冒烟
scripts/build.sh clean    # 从零重来
```

依赖（Arch 为例）：

```bash
sudo pacman -S qt6-base onnxruntime-cpu gdcm sqlite nlohmann-json libtiff
```

Debian/Ubuntu：

```bash
sudo apt install qt6-base-dev libonnxruntime-dev libgdcm-dev \
                 libsqlite3-dev nlohmann-json3-dev libtiff-dev
```

> 项目要求 **Qt ≥ 6.5**、CMake ≥ 3.21。

---

## 二、打包

### Linux：自包含绿色 tar.gz

在 **Ubuntu 20.04 容器**里构建（锁定 glibc 2.31 基线），
运行库（Qt / ONNX Runtime / GDCM / libtiff）自动收进包内，解压即用。

```bash
scripts/package-linux-docker.sh
# 产物：build/linux-package-out/WeldInspector-<版本>-linux-<架构>.tar.gz
```

需要本机有 docker。首次构建会拉镜像、装 Qt 与 ONNX Runtime，比较慢。

打包流程会自动做这些事（见 `cmake/BundleRuntime.cmake`）：

1. `file(GET_RUNTIME_DEPENDENCIES)` 收集非系统共享库到 `lib/`
2. 复制 Qt 插件（`platforms` / `imageformats` 等）到 `lib/qt6/plugins/`
3. 用 `patchelf` 给所有 `.so` 写死 RPATH，生成 `qt.conf` 与启动脚本
4. 解压后用随包运行库跑 `--selftest` 冒烟，依赖没收齐就直接报错

> ⚠️ 不要在 Arch 等滚动发行版上直接出发布包：glibc 太新，
> 二进制在 Ubuntu 20.04 上会 `GLIBC_2.xx not found`。

**在干净的目标系统上验收**（强烈建议每次发布前跑）：

```bash
scripts/verify-linux-package.sh build/linux-package-out/WeldInspector-*.tar.gz
```

它会在一个**全新的 `ubuntu:22.04`** 容器里（系统未装 Qt / ONNX Runtime / GDCM）
解压运行 `--selftest`，并断言 `ldd` 无未解析依赖。证明「解压即用」而不只是
「在构建机上能跑」。换 `WELD_VERIFY_IMAGE=kylin-v10-base` 之类即可验证国产 OS。

### Windows：NSIS 安装包 + 绿色 ZIP

必须在 **Windows** 上构建（本仓库的 Linux 环境出不了 PE 二进制）。

准备：

| 组件 | 说明 |
|---|---|
| Visual Studio 2022 | 勾选「使用 C++ 的桌面开发」 |
| CMake | ≥ 3.21 |
| Qt 6.5+ | 官方 Installer，选 **MSVC 2019/2022 64-bit** |
| vcpkg | 设置环境变量 `VCPKG_ROOT` |
| NSIS 3.x | 生成 `.exe` 安装包用；没有也能出 ZIP |
| ONNX Runtime | 解压 `onnxruntime-win-x64-<版本>.zip` |

vcpkg 的依赖（GDCM、libtiff、SQLite、nlohmann/json）由 `vcpkg.json`
清单自动安装 —— 即 `find_package` 所需的 GDCM 无需手工编译。

一键构建：

```powershell
./scripts/build-windows.ps1 `
    -OrtDir C:\deps\onnxruntime-win-x64-1.20.1 `
    -QtDir  C:\Qt\6.5.3\msvc2019_64
# 产物：build/windows/dist/WeldInspector-<版本>-win64.exe / .zip
```

脚本内部用 `build.sh` 的等价流程：CMake 配置（vcpkg 清单模式）→
MSVC 编译 → ctest → `windeployqt` 摆 Qt 运行库与插件 →
`file(GET_RUNTIME_DEPENDENCIES)` 补 ONNX/GDCM 的 DLL → CPack 出 NSIS/ZIP。

---

## 三、模型文件

模型（`.onnx`，约 393MB）**默认不随包分发**。把它放到用户数据目录下的
`models/` 即可，程序启动会扫描：

| 平台 | 路径 |
|---|---|
| Linux | `~/.local/share/weldinspector/models/` |
| Windows | `%LOCALAPPDATA%\weldinspector\models\` |

需要整包时加 `-DWELD_WITH_MODEL=ON`（`cmake/Install.cmake`）。

---

## 四、目录结构

```
cmake/
  WeldDependencies.cmake   找齐 Qt6 / SQLite / libtiff / GDCM / ONNX Runtime
  Install.cmake            安装规则 + Windows windeployqt
  BundleRuntime.cmake      Linux/Windows 运行库收集（自包含绿色包核心）
  Packaging.cmake          CPack：NSIS / ZIP / TGZ
packaging/
  linux/                   .desktop、qt.conf、启动脚本模板、安装说明
  windows/weldinspector.rc.in   exe 图标 + 版本信息
Dockerfile.package         Linux 发布包构建镜像（Ubuntu 20.04 基线）
vcpkg.json                 Windows 第三方依赖清单
scripts/
  package-linux-docker.sh      出 Linux 绿色包（宿主入口）
  package-linux-in-docker.sh   容器内的配置/编译/测试/打包/冒烟
  verify-linux-package.sh      在干净的目标系统容器里验收绿色包
  build-windows.ps1            Windows 一键构建打包（MSVC + vcpkg + NSIS）
```

运行时的资源定位见 `src/app/paths.cpp`：
exe 在 `bin/`，资源在 `share/weldinspector/`（该布局由
`AppPaths::resourcePath()` 的候选路径覆盖）。

---

## 五、构建环境的版本约束（改代码前请先看）

Linux 发布包用 **Qt 6.5.3**（官方预编译，基于 RHEL 8.4 / glibc 2.28），
这样才能在 Ubuntu 20.04（glibc 2.31）上运行。因此：

* **不要用 Qt 6.6+ 才引入的 API**。已为此修掉两处：
  `QUuid::Id128Bytes` / `QUuid::Id128`（6.6 才有）、以及漏掉的 `<QtEndian>`。
  可用 `WELD_VERIFY_IMAGE=ubuntu:20.04` 跑验证脚本兜底。
* **不要用 CMake 4 的专有行为**：构建镜像里钉的是 `cmake>=3.27,<4`。
* **ONNX Runtime 1.20 没有 `SessionOptions::AppendExecutionProvider_CPU`**
  （1.29 又加回来了）。代码里由 `appendCpuProvider()` 统一兜住 ——
  它是**故意的空函数**，因为 CPU 本就是 ORT 的默认 EP 兼兜底。
* 测试用例必须能在无头环境跑：`tests/CMakeLists.txt` 里给 `core` 与 `smoke`
  都设了 `QT_QPA_PLATFORM=offscreen`。

## 六、许可证

第三方组件（Qt 6、ONNX Runtime、GDCM、libtiff、SQLite、nlohmann/json、
思源黑体）的许可证与清单见 `LICENSES/`，并随安装包分发到
`share/weldinspector/LICENSES/`。Qt 以动态链接方式使用（LGPL-3.0）。

---

## 七、DR 评片子系统（`src/dr/`）

`src/dr/` 是**工业射线检测（DR/CR）评片软件**子系统，架构沿用 labelme 的
Canvas / Shape / Tool / JSON 四层模型，叠加工业评片特有能力：窗宽窗位、
电子黑度计、像素间距校准、评定框、评片说明表单。

### 定位：复核台，不是独立评片软件

影像**只能来自 AI 检测入库的结果**（`Repository::listImages()`）。
没有「导入图片」「打开文件夹评阅」入口 —— 复核的对象必须是已检出的缺陷，
看新片子走「智能评片」页。主窗口第 2 个导航项即复核台。

### 布局

| | 左（~340px） | 中（自适应） | 右（~300px） |
|---|---|---|---|
| | PropertyPanel<br>缺陷复核 / 评片信息 / 图片工具 / 设置 | ImageCanvas<br>16bit + W/L + 标尺 + 叠加框 | ImageListPanel<br>仅 DB，可复核的影像 |

属性面板放左边是因为复核的动线是「看着缺陷改属性」—— 手在左、目光在中间。

### 与推理链路的分工



| 路径 | 入口 | 像素 | 变换 | 用途 |
|---|---|---|---|---|
| 推理 | `weldcore/core/decode.cpp` | 8bit RGB | modality LUT + VOI 归一化 + 反相 | 送 ONNX 检测缺陷 |
| 复核 | `dr/io/RawDecoder.cpp` | **16bit 原始灰度** | 只做 modality LUT | 吸管 / 黑度计 / 窗宽窗位 |

推理路径的 VOI 归一化是**模型契约**（模型就是在这套预处理上训的），一个字
都不能改。复核路径必须拿原值 —— 归一化之后 16bit 的高灰度区分辨率就没了，
而判读缺陷恰恰依赖那个区分度。

两者是同一份像素的两种降维，**不能互相替代**：8bit 已经丢掉了高灰度区的
分辨率，黑度计算出来的数没有意义。

复核台采用**两段式加载**：先用库里的预览 JPEG 占位（几十毫秒出首屏），
后台解原图 16bit，完成后替换。**定量与黑度永远只用原图** —— 预览图仅用于
占位，其有损性由 `ImageData::fromQImage` 的 `lossy` 标志标记，UI 会明确
提示当前数据不可用于测量。

### 分层铁律

```
src/dr/core/  与 src/dr/io/   不得 #include <QtWidgets>
src/dr/ui/                    不得直接调 GDCM / DCMTK（解码一律经 src/dr/io/RawDecoder）
src/dr/                       不得依赖 Repository（DB 逻辑全在 src/ui/review/）
```

### 构建与验证

```bash
scripts/build.sh          # 配置 + 编译
ctest --test-dir build --output-on-failure    # 全部测试（含 dr_core / dr_gui）
```

单元测试覆盖 Prompt §八点名的三块：

| 测试 | 覆盖 |
|---|---|
| `dr_core` | LUT 映射 / 几何换算 / 黑度（含相对值 vs 人工打点）/ 影像统计 |
| `dr_gui` | 主题、画布坐标换算、叠加框与像素对齐、16bit 抬升、面板插槽、**13 个图标非空白且可区分 / 跟随主题换色**、**像素间距拉线标定**、等级下拉在英文下仍存稳定值、**框的拖动与缩放（含最小尺寸钳制、往返不漂移、软删框无把手）** |
| `review_document` | **save→load 逐字段相等**（M5 验收）/ 两代往返不漂移 / 输出仍是合法 labelme / 缺字段与坏标注容错告警 |
| `tools` | ToolMode 分发 / 黑度区域统计 / **导出的图必过 LUT** / 16bit 归档逐点等值 / 图片+JSON 回读闭环 / 直尺不进互斥组 / 快捷键自定义与冲突检出 / **多语言真查出译文** |
| `review_page` | 工具栏真在布局里且可见（**单行**）/ 三栏顺序 / 13 个动作全在工具栏上 / 直尺是开关不是模式 / **英文界面真的渲染出英文** / **拖角改大小真的落库且理由可区分** / PNG 截图 |
| `encoding` | 拦住 `QString::fromLatin1(<含中文>)` 造成的界面乱码 |
| `smoke` | 端到端；另含「复核台叠加框 ↔ DB 缺陷必须 1:1」「预览图不得缩放」两条不变量 |

手测：启动后点左侧「复核台」，应看到属性面板在左、黑底画布居中、影像列表
在右，顶部**单行工具栏共 13 个动作**，状态栏中段 `W:xx L:xx S:x.xx`。先在
检测，回「复核台」即可看到该影像与它的缺陷框。

复核动线：默认是「框选区域」工具 → 在图上拖出框补录漏检 → 鼠标移到已有框上
直接拖动校正位置，移到**角或边**上拖动改大小（不必先点选）→ 左栏「缺陷复核」
页改类别 / 等级 / 删除 / 恢复 → 点「确认评定」→ 换下一张继续。要看别的片子
直接点右栏列表。

| 鼠标位置 | 光标 | 效果 |
|---|---|---|
| 框内部 | 四向移动 | 整框平移 |
| 框的 4 个角 | 斜向双向 | 同时改两个方向 |
| 框的 4 条边 | 单向 | 只改那一个方向 |

把手的尺寸是屏幕像素，不随缩放变；拖动与缩放在变更历史里记的是**不同**
的理由（「校正框位置」/「调整框大小」），便于事后区分是在纠正定位还是
在补 AI 没框全的部分。

**单行 13 项**（图标由 `dr/ui/IconFactory` 程序化绘制，语义与功能一一对应）：

| 分组 | 动作 |
|---|---|
| 看图 | 自适应大小、恢复原图 |
| 调图 | 增加对比度、降低对比度、正负片、左右翻转、逆时针旋转 90°、顺时针旋转 90° |
| 画布操作 | 拖动画布、框选区域、直尺（开关） |
| 导出与元数据 | DICOM 图元数据、另存为 |

「另存为」一次写出**图片 + 同名 labelme JSON**：格式由文件对话框的过滤器
决定（PNG / JPEG / BMP / TIFF），TIFF 保留 16bit 原始灰度供归档，
其余格式按当前窗宽窗位导出显示图并烧入缺陷框。

### 多语言

源语言是**中文**（文案直接写在 `tr(...)` 里），只有繁体与英文需要翻译文件：

```bash
cmake -S . -B build && cmake --build build        # 自动把 translations/*.ts 编成 .qm
cmake --build build --target translations         # 改了文案后重新提取 .ts
```

在「复核台 → 设置」页签里切换语言，**重启后生效**（Qt 的运行时翻译要求
每个控件补一套 `retranslateUi()`，收益只是少点一次重启）。

⚠️ 需要 `lrelease`（多数发行版在 `qt6-tools` 包里）。找不到时构建会
打印一行提示并**照常成功**，只是界面保持中文。可用
`-DWELD_LRELEASE_EXECUTABLE=/path/to/lrelease` 显式指定；版本必须与
所用 Qt 一致。

未覆盖：模型 / 规则 / 历史 / 日志这几个管理页仍只有中文 —— 它们的
文案还大量使用 `QStringLiteral`，要支持多语言得先改成 `tr()`。

### 快捷键

「设置」页 →「快捷键」分组可直接录制。`Esc`、空格、方向键、`Tab`、
回车被保留为系统退路，不可改动。两处冲突会标红并说明和谁撞了 ——
Qt 对同键多动作不报错，只是其中一个永远不触发。

自定义值存在 `QSettings` 的 `shortcuts/<动作 id>` 下；id 是稳定的
ASCII（`QAction::objectName`），**不是**界面文字，所以切语言不会让
用户的设置失效。

### 进度

里程碑 M1~M7 的进展与每阶段「已知限制」见 [`CHANGELOG.md`](CHANGELOG.md)。
