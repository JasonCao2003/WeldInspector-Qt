# 变更日志

本文件记录**DR 评片子系统**（`src/dr/`，即「工业 DR 评片软件」Prompt 的
M1~M7）的进展，同时记录对本仓库既有代码的修改。

格式参考 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/)。

> **1.0.0**（2026-10-10）— 首个正式版本，本版发布 **Linux** 自包含绿色包
> （`WeldInspector-1.0.0-linux-x86_64.tar.gz`）。以下全部条目均属本版本。

---

## [重构] 移除多语言（i18n）实现 — 1.0.0

工业单机场景用不到多语言，维护翻译反而是负担。整体移除，界面**仅中文**。

### 删除

- `src/app/language.{h,cpp}`（`AppLanguage`：候选语言 / 显示名 / 读写 QSettings /
  装 `QTranslator`）。
- `translations/`（`weldinspector_zh_TW.ts` / `weldinspector_en.ts` / `README.md`）。
- 设置页「界面 → 界面语言」下拉、`SettingsPage::onLanguageChanged()`。
- CMake 里整段翻译构建（`find_program(lupdate/lrelease)`、`.ts → .qm`、
  `weld_translations` 目标、安装 `.qm`、`translations` 提取目标）。
- `main.cpp` 启动时的 `AppLanguage::install(app)`。
- 测试：`tst_tools` 的 5 条语言用例、`tst_review_page` 的
  `englishLanguageActuallyRendersEnglish`（含 `review_page_en.png` 截图产出）。

### 改为纯字面量

- 全仓 `tr(...)` → `QStringLiteral(...)`；`QCoreApplication::translate("ctx", ...)`
  → `QStringLiteral(...)`；`QT_TRANSLATE_NOOP("ctx", ...)` → 裸字面量。
- 删掉两个翻译辅助函数（`ToolBarBuilder.cpp` / `review_document.cpp` 里的
  `QString tr(const char*)`）。
- ⚠️ 稳定标识仍走 `QAction::objectName`（不是界面文字），所以以后改文案
  不会让快捷键设置失效 —— 这条约束保留。

### 文档 / 清理

- `README.md`：删「多语言」章节与目录树里的 `translations/`，7.7 改为
  「界面仅中文」；`待完善清单.md` 删多语言相关条目并重排编号。
- `.gitignore` 去掉 `*.qm` 规则。

---

## [重构] 人工复核右栏收拢 + 点击图中缺陷弹「复核操作」 — 1.0.0

### 改动

右栏原为四页签（缺陷复核 / 评片信息 / 图片工具 / 设置），信息密度低、与
「对着 AI 结果逐条确认」的动线不符。收拢为「缺陷列表 + 质量等级」两块：

| 页签 / 控件 | 去向 |
|---|---|
| 缺陷列表 | **保留**（表格 + 一行影像级小按钮：间距标定 / 导入） |
| 质量等级 | **保留**，并入原「评片信息」的标准下拉 |
| 评片信息 | 标准 →「质量等级」；合格 / 不合格单选由「评定结论」代表 |
| 图片工具 | 移除；W/L 与缩放读数移到状态栏的 permanent widget |
| 设置 | 语言 → 左侧「设置」页；默认间距 / 十字光标 / 同步标尺随页签移除 |
| 复核操作（类别 / 等级 / 备注 / 删除 / 恢复）| 移入点击图中缺陷时的对话框 |

`PropertyPanel` 回到「外部页签容器」的定位，不再内置任何与数据库 / 应用
设置耦合的页面。

### 交互

* 点缺陷列表某行 → 图中高亮该框并出现缩放把手，可直接拖角改大小；
* 点图中的缺陷框 → 弹出「复核操作」对话框（改类别 / 等级 / 备注，删除 / 恢复）。

⚠️ 弹窗**不能**直接接 `ImageCanvas::overlayClicked`：该信号在**鼠标按下**
时发出，此后画布才把自己置成「正在拖动这一条」。若在信号槽里 `exec()` 模态，
随后的鼠标释放会被对话框吃掉，画布永远等不到释放 —— 表现是「关掉对话框后
框跟着光标跑，松手才落位」。改为在 `ReviewPage::eventFilter` 里监听视口的
鼠标**释放**，用按下 / 释放的位移差判定是不是一次「点击」（拖动框 / 缩放 / 画框
都不算），再用 `QTimer::singleShot(0)` 延后一拍弹窗，等画布把这轮释放处理干净。

### 数据

导出评定 JSON 的评片标准改读 `DefectPanel::standard()`；`verdict` 与
`qualityGrade` 同源，都由「评定结论」下拉写入。

### 设置页改为子模块切换

「设置」页原把六组（运行参数 / 模型管理 / 缺陷类别 / 评定配置与判据 /
快捷键 / 数据）纵向铺开，要一路滚到底。改为**顶部一排可勾选按钮**点击切换，
下方 `QStackedWidget` 每次只显示一组；每组各自包在 `QScrollArea` 里，
长页面（快捷键、评定判据）各滚各的。

### 设置页表格列宽自适应（内容为主 + 填满剩余）

设置页的四张表（模型 / 缺陷类别 / 评定判据 / 快捷键）列宽改为**自适应**：

- 每列先按 **表头 / 单元格文字 / 单元格控件（快捷键录制框）** 最宽者定基准；
- 总宽小于视口时，把富余**按基准比例摊平填满**；
- 超出时按比例压缩但不低于最小宽度（压不下则横向滚动）；
- 列仍是 `Interactive`，可手动拖动（拖动结果在下一次尺寸变化 / reload 前保留）。

新增 `fitColumnsToContent()`。`SettingsPage` 装了一个事件过滤器，在每张表
viewport 的 `Resize` / `Show` 时重跑它 —— 这样窗口大小一变，列宽就跟着
「内容为主 + 填满剩余」地重排。`fitColumns()`（比例固定宽度）仍给别的页面用。

### 数据目录可修改并可整体搬迁

「设置 → 数据」新增「更改数据目录…」：选一个新目录后，把现有数据（原图、
展示图、导出、日志、模型、数据库及 WAL/SHM）**整体移动**过去，并记进
QSettings（显式 org/app，因为 `AppPaths::create()` 在 QApplication 之前
就要读它）。重启后按新目录打开数据库。

因为库里存的是**相对路径**，数据库记录不受搬迁影响。

⚠️ 数据库文件在运行中是打开着的：同盘用 rename（原子），跨盘退回
「复制 + 删除」；移动前先 `PRAGMA wal_checkpoint(TRUNCATE)` 把 WAL 落盘，
否则只搬 `.db` 会丢最近的写入。移动完成提示重启 —— 本进程的 `AppPaths`
仍指向旧目录。

⚠️ 已知边界（Windows）：正在写入的 `weldinspector.db` / 日志文件被系统锁定，
rename 失败、复制后也删不掉原文件，搬迁会中途报错。遇到时请**关闭程序后
手动移动**整个数据目录，再到设置里改路径（不影响 Linux）。

目标必须是空目录；新旧目录互相包含一律拒绝。

### 直尺改为图上测距

工具栏「直尺」由「切换画布边缘 mm 刻度尺」改为**图上测距工具**：

- 点第一个点 → 移动鼠标实时预览 → 再点第二个点落线；
- 线上直接标长度：已标定显示 mm，未标定显示 px 并注明「未标定」；
- 可累计多条；右键清空，Esc 取消进行中的一条；
- 测距线只画在画布上，**不落库**；换图 / 旋转 / 镜像时清空。

新增 `ImageCanvas::setMeasureEnabled / clearMeasurements / measurementCount`
与 `measurementAdded` 信号。画布边缘刻度尺（`setRulersVisible`）随之下线，
`Theme::Canvas::kRuler`、`kZRuler` 一并删除（不再有永远走不到的绘制分支）。

⚠️ 交互与「像素间距标定」不同：标定是按下-拖动-松开的一次性动作；测距是
点-移动-点。两者都在 `ImageCanvas` 里处理，但测距优先于工具分发，且在测距
模式下点击不会弹「复核操作」对话框（`ReviewPage::eventFilter` 已加判断）。

「根据像质计标定 mm/px」本期不做；长度换算仍用当前像素间距（DICOM 或
人工标定值）。

### 设置新增「界面」分组：语言 + 深/浅主题

设置页新增「界面」子模块，集中三个选项：

- **界面语言**：从「运行参数」移过来（行为不变，切换后重启生效）；
- **界面主题**：深色（黑底）/ 浅色（白底），`UiSettings::darkTheme` 持久化，
  启动时按它应用；
- **缩放步长**：鼠标滚轮每一格的缩放幅度（%，默认 15），即时套到人工复核的
  画布上（`SettingsPage::zoomStepChanged` → `ReviewPage::setZoomStepPercent`）。

⚠️ 滚轮缩放步长老值是 `1.0015`（每格 **0.15%**）—— 几乎滚不出变化，正是这次
要修的。新实现按百分比计算：`factor = (1 + percent/100)^(angleDelta/120)`，
`UiSettings::zoomStepPercent` 持久化，钳在 [5, 100]。

### 修复：只能缩小、不能放大

`ImageCanvas::scheduleFitAfterResize()` 的判据**方向反了**：它是「当前缩放与
fit 差 >5% 就重适配」。放大时（差得远）滚动条出现 → viewport 尺寸变化 →
resizeEvent → 被拽回 fit；缩小不改变滚动条、不触发 resize，反而生效 —— 于是
表现为「只能缩小、不能放大」。

改为跟踪一个 `autoFit_` 状态：`fitToView()` 置真、`setZoom()` 置假；只有
处于自动适配状态时，窗口尺寸变化才重适配。用户手动缩放后 resize 不再抢他的
缩放。

`Theme` 拆成 `Dark` / `Light` 两套色板 + 一份共用 QSS 模板，新增
`Theme::apply(app, dark)` 与自绘用的 `accentHover()/disabled()/panel()`。

⚠️ 关键点：图标颜色是 `ToolBarBuilder::build()` 时按**当前调色板**烘进
QPixmap 的，切主题后必须重画。做法是把每个动作的字形存进一个 property,
切主题时 `ToolBarBuilder::refreshIcons()` 按新调色板重画
（`ReviewPage::refreshToolbarIcons` → `MainWindow::refreshToolbarIcons`）。

⚠️ 画布**始终纯黑**（`Theme::Canvas` 与主题无关）—— 暗环境读片是硬要求，
浅色主题只改面板/工具栏/菜单，不动图像区。

### 复核页体验优化（参考 labelme）

- **选中框的键盘操作**：`Delete`/`Backspace` 软删、`Ctrl+D` 复制一条、
  方向键 ±1px 微调（`Shift` = 10px）。画布发 `overlayDeleteRequested` /
  `overlayDuplicateRequested`，方向键复用 `overlayMoved` 写库路径。
- **右键上下文菜单**（监听右键**释放**后延后一拍弹）：框上 → 编辑 / 复制 /
  删除 / 恢复；空白 → 隐藏叠加框、适应宽度、撤销 / 重做。
- **叠加框显隐与类别过滤**：`DefectOverlay::hidden`（仅显示层，不落库）+
  画布命中 / 把手跳过隐藏框；右栏加「类别过滤」下拉与「隐藏叠加框」勾选，
  列表与画布同步。
- **叠加透明度**：右栏滑杆（10%–100%）→ `ImageCanvas::setOverlayOpacity`
  （`QGraphicsItem::setOpacity`）。
- **「适应宽度」入口**：接进上面的右键菜单（`fitToWidth()` 早就有实现，缺入口）。
- **撤销 / 重做**（Ctrl+Z / Ctrl+Shift+Z / Ctrl+Y，右键菜单也有）：
  在**内存暂存**里撤销 / 重做（见下「暂存 + 确认修改」）。

⚠️ 撤销栈在 `DefectPanel` 析构时要先 `disconnect` 再接 `indexChanged`：
`QUndoStack` 析构会 `clear()` → 发下标变化 → 槽里 `refreshTable()` 会去碰
已经删掉的子控件（实测析构期 SIGSEGV）。

### 复核改为「暂存 + 确认修改」

复核界面不再「改一下立刻写库」。所有缺陷改动（移动 / 缩放 / 类别 / 等级 /
备注 / 新增 / 删除 / 恢复）先在**内存工作副本**（`DefectPanel::defects_`）里改：

- `Ctrl+Z` / `Ctrl+Y`（以及 `Ctrl+Shift+Z`）在内存里撤销 / 重做（快照式
  `QUndoCommand`）。按键在 **`ImageCanvas::keyPressEvent`** 里识别后发
  `undoRequested` / `redoRequested` 信号转发到撤销栈 —— 画布拿着焦点，最稳；
  页面级 `QAction` 快捷键在本项目里不生效（已保留作兜底）。
- 右栏「确认修改」按钮把**全部**未确认改动一次性写库（走 Repository，
  审计链照旧）；确认后清空撤销栈（**不能再撤**）；
- 未确认时切换影像 / 切换页面 / 退出程序 → 弹「确认修改 / 放弃修改 / 取消」，
  取消则中止该动作（切页会切回人工复核页）；
- `committed_` = 上次落库快照，`defects_ != committed_` 即「有未确认改动」。

⚠️ 写库时按 `committed_` 与 `defects_` 的差异逐条调用 `modifyDefect` /
`deleteDefect` / `restoreDefect` / `addManualDefect`。新增行先给负的临时 id，
确认后再从库里取回真 id。

⚠️ **移除右栏「变更历史」入口**（按钮 + 弹窗）。审计仍照写
（`defect_change_log` 不删），只是界面不再提供查看入口 —— 用户明确不需要。

### 复核页工具改为「单选」+ 默认拖动画布

- 进入人工复核页默认**拖动画布**（原来默认「框选区域」）。
- 「拖动画布 / 框选区域 / 直尺」三个可勾选工具进**同一个互斥组**，任何时刻
  只有一个在按（原来直尺不在组里、可与拖动/框选同时按）。
- **点缺陷列表里的某一行** → 三个工具全部取消勾选，画布进入「选择」态：
  可选中 / 移动 / 缩放**已有**框，但**不画新框、不平移、不测距**
  （`ImageCanvas::ToolMode::kInspect` 现在也支持拖动与缩放把手）。
- 换图不再强行把工具重置成「框选区域」；由进入页面时设的默认值决定。

### 叠加框不再在框上显示文字（用颜色区分）

`CanvasOverlayItem` 不再画「框上方两行文字」（类别 + 置信度/等级/尺寸）。

- 类别靠**颜色**区分：与右栏缺陷表「类别」列同色（都走 `colorForLabel`），
  扫一眼列表就能对上图中颜色。
- 删掉了整套标签绘制与跨 item 的**标签避让**上下文（`OverlayLabelContext`、
  `labelRect/paintLabel`、`ImageCanvas::overlayLabels_`）——它们是死代码了。
- 文字信息（置信度 / 等级 / 尺寸 / 类别）仍在右栏表格里。

⚠️ 导出留痕图**默认仍带类别文字**；是否烧框 / 带字由导出前的选项决定（见下）。

### 导出可选「是否烧录标注 / 是否带类别文字」

复核「另存为」与历史「批量导出」在导出前弹一个**导出选项**小对话框：

- ☑ 烧录缺陷框到图片上（对应既有的 `ExportOptions::burnOverlays`）
- ☑ 显示类别文字（框上沿）（新增 `ExportOptions::burnText`，仅在上一项勾选时可用）

于是「交干净底图排版」= 两项都取消；「交带框不带字的对照图」= 只勾框；
「交完整评片结论」= 两项都勾。

- `renderDisplayImage(...)` 增加 `burnText` 形参（默认 true，不破坏既有调用）。
- 复核「另存为」在 16bit TIFF（`renderGray16`，本来就不含叠加框）时**不弹**此框。
- 历史「批量导出」**问一次、应用到本批全部**影像。
- 新增 `ui/export_options_dialog.{h,cpp}`。
- 标注 JSON 始终导出，不受选项影响。

### 修复：导出 JSON 的 `imagePath` / 位深与实际写出的图不一致

- **`imagePath` 指向不存在的文件**：复核「另存为」与历史「批量导出」以前把
  库里的**原始文件名**（如 `IMG_xx.tif`）写进 JSON 的 `imagePath`，而实际
  写出的是 `a.png` / `<id>_<原名>.png`。把 JSON 交给 labelme 时，它按
  `imagePath` 找底图 → 找不到，标注悬空。
  现在两处都写**实际导出的图片文件名**（`dr::io::exportImageFileName()`，
  与落盘命名同一套规则：剥掉用户写的后缀、按 format 补），与图同目录同名前缀。
- **位深不一致**：`imageBitDepth` 以前恒为 16，哪怕导出的是 8bit 的
  PNG / JPEG / BMP。现在 8bit 导出写 8，只有 16bit TIFF 归档路径写 16。

### 修复：导出的 JSON 被 labelme 拒绝加载（`flags` 不是全布尔）

labelme 要求每个 shape 的 `flags` 是 **`str -> bool`**。我们以前把
`confidence` / `severity_level` / `source` / `comment` / `result_id` 这些
非布尔元数据也塞进 `flags`，labelme（7.x）判定文件损坏：

```
shapes[0]: flags must be dict of str to bool:
{'comment': '', 'confidence': 0, 'result_id': 1, 'severity_level': 1, 'source': 'REVIEW'}
```

改法（`labelme_json.cpp` 与 `review_document.cpp` 两处同一套）：

- `flags` 只写真正的布尔开关（`is_over_limit` 等，`int 0/1` 也会被强制成 `bool`）。
- 其余元数据写进每个 shape 的**扩展对象 `weld`**。labelme 忽略未知键；
  我们自己的 `readLabelme` / `readReviewDocument` 读回时把 `weld` 并回
  `flags`，所以 `ReviewShape.flags` 对外仍是「一整包元数据」，round-trip 不变。

### 复核页手势：Ctrl+滚轮缩放 / Shift+滚轮横移 / 滚轮纵移 + 修好「拖动画布」

`ImageCanvas::wheelEvent` 之前**任何滚轮都缩放**。改为（对齐主流看片 / labelme）：

| 手势 | 行为 |
|---|---|
| `Ctrl`（macOS 也认 `⌘`）+ 滚轮 | 以**光标为锚点**缩放（步长见「界面 → 缩放步长」） |
| `Shift` + 滚轮（或横向滚轮） | 左右平移 |
| 滚轮 | 上下平移 |

优先用 `pixelDelta`（触控板连续滚动），没有才用 `angleDelta`（鼠标每格 120）。

⚠️ **「拖动画布」工具以前是坏的**：`handleToolPress()` 只把 `panning_` 置位，
`mouseMoveEvent` 里没有任何代码真的去滚 —— 按钮点了没反应。现在按下时记下
起点视口坐标与滚动条值，移动时按位移反向拖滚动条；中键 / `Shift`+左键的临时
平移同样走这条路径。拖拽期间光标是 `ClosedHand`，松开还原。

### 历史任务页：多选 + 批量软删除 / 恢复

- 表格改 `ExtendedSelection`（Ctrl / Cmd 点选、Shift 连选）。
- 「软删除」「恢复」改为对**选中集合**批量执行，确认框带条数。
- ⚠️ 顺手修一个既有坑：`image_id` 原来靠**行序**（`rowImageIds_`）映射，
  但表格开着排序，点过表头排序后行序与查询顺序不一致 → 会删错 / 进错片。
  改为把 `image_id` 存进第 0 列的 `Qt::UserRole`，取用时从单元格读。

### 复核改位置 → 来源标记为「复核」

复核员在人工复核里**移动 / 缩放**缺陷框后，`Repository::modifyDefect` 在写回
新坐标的同时把 `defect_result.source` 改为 `REVIEW`（界面显示「复核」）。

- 新增稳定代码 `SOURCE_REVIEW = "REVIEW"` + `sourceLabel()`（AI / 人工 / 复核）；
  右栏「来源」列、智能评片页的来源列与虚线框都跟着区分。
- ⚠️ **只有改位置**触发；改类别 / 等级 / 备注不动来源（用户明确要求）。
  已经是 REVIEW 的不重复写。
- 与 `MANUAL` 一样，`REVIEW` 缺陷在**重新检测**时不会被 `replaceAiDefects`
  清掉（它只删 `source='AI'` 的）—— 人工校正的位置得以保留；代价是重检后
  该缺陷会另出一条 AI 框，需要人工对照（与既有 MANUAL 行为一致）。

### 历史任务页：分页器 + 批量导出（图片 + JSON）

- **分页器**：`每页` 下拉（10 / 50 / 100 / 200 / 500）+ 首页 / 上一页 / 下一页 /
  末页 + 「第 x / y 页」。总数用 `Repository::countImages`，取页用
  `listImages(limit, offset)`（原来一次取 2000 条、没有分页）。
- **批量导出**：操作条新增「批量导出（图 + JSON）」。**选中优先，否则当前筛选
  全部**；选一个目录后逐张导出：
  - 图片 = **渲染显示图**（`decodeRaw` 取 16bit → 默认窗宽窗位 LUT →
    `renderDisplayImage` 烧上缺陷框）；
  - 同名 JSON = `buildLabelme(...)`（含类别 / 置信度 / 严重度 / 超标 / 来源）。
  - 输出名带 `image_id` 前缀，避免不同目录下同名文件互相覆盖；
    解码失败会退回展示图，仍失败则计入失败列表。
  - 有 `QProgressDialog`，可取消。
- 顺带：导出范围用第 0 列 `Qt::UserRole` 里的 `image_id`（排序下不会取错行）。

### 「设置」移到顶部菜单栏

左侧导航不再有「设置」；顶部菜单栏在「文件 / 帮助」之间加了一个可点击的
「设置(&S)」（`Ctrl+,`）。为支持「导航行 ≠ 页号」，`kNavEntries` 增加了显式
`page` 字段，导航 `currentRowChanged` 改为映射到页号；设置页用
`MainWindow::openSettings()` 直接切 stack（并清掉导航选中）。

### 「日志」移到帮助菜单 + 每个日志文件只留 200 条

- 左侧导航去掉「日志」；帮助菜单新增「日志(&L)」（`Ctrl+L`）打开日志页，
  原来的「打开日志目录」改为「打开日志目录(&D)」（不再占 `Ctrl+L`）。
  `MainWindow::openLogs()` 与 `openSettings()` 一样直接切 stack / 清导航选中，
  `gotoPage(kPageLogs)` 也走它。
- **日志文件本身**只保留最新 `kLogMaxEntries = 200` 条记录：
  `Logger::writeTo` 每写一条就自增计数，超过 200 即 `trimToMaxEntries()` ——
  按**记录**（不是行）裁，traceback 续行跟着所属记录一起保留 / 一起裁掉；
  跨天轮转后计数归零，追加打开时先从磁盘把存量数出来。
- 顺带修掉一个潜伏 bug：跨天轮转关掉文件后没有补开，紧随其后的那条记录
  会写进已关闭的句柄（静默丢失）。
- 日志页「行数」默认改为 200，底部说明补上「每个文件最多保留最近 200 条」。

---

## [修复] 点「设置」页闪退 + 出厂快捷键撞键 — 1.0.0

### 症状

点一下左侧导航的「设置」，程序直接退出。

### 原因：无限递归 → 栈溢出

`SettingsPage::refreshShortcutConflicts()` 会改单元格的**样式**
（`setBackground` / `setToolTip`），而 `QTableWidget` 的样式改动同样会发
`cellChanged`。这个信号连着 `onShortcutEdited()`，而它末尾又调回
`refreshShortcutConflicts()`：

```
改样式 → cellChanged → onShortcutEdited → refreshShortcutConflicts → 改样式 → …
```

栈溢出，SIGSEGV。栈上是一长串交替出现的
`refreshShortcutConflicts` ↔ `QTableWidgetItem::setData`。

### 修法：把「编辑」和「渲染」彻底分开

不只是加一道信号闸 —— 那只是把环按住。根子在于**这套表格用「改单元格文本」
当编辑入口**，于是渲染（改样式）和编辑（改文本）走的是同一条信号路径。

改成用 `QKeySequenceEdit` 作单元格控件：

| | 改前 | 改后 |
|---|---|---|
| 编辑入口 | 用户往单元格里**打字符串** `Ctrl+Alt+Shift+F9` | 点一下，**直接按键**录制 |
| 编辑信号 | `cellChanged`（渲染也会发） | `keySequenceChanged`（只有编辑会发） |
| 拼错键名的后果 | 静默失效 | 不存在这个问题 |
| 清除绑定 | 选中后按 Delete | 输入框右侧的 ✕ |

同时给 `reloadShortcuts()` 与 `refreshShortcutConflicts()` 各加一道
`QSignalBlocker` + 重入闸 —— 两道都要：只靠一道的话，将来有人在别处改表格
样式又会踩同一个坑。

⚠️ 重建表格前要**逐个 removeCellWidget**。`setRowCount(0)` 不会删除
`setCellWidget` 装进去的控件，它们会作为子控件一直留着，反复切页时越积越多，
而且旧控件上还挂着指向已失效行的 lambda。

### 顺带修掉：出厂快捷键自己撞了

截图里那句「有 2 组快捷键冲突」暴露出来的 —— **「顺时针旋转 90°」和「直尺」
都绑了 `R`**。

同键多动作时 Qt 不报错，只是其中一个**永远不触发**。也就是说「直尺」或
「顺时针旋转」一直是坏的，却没人发现 —— 因为设置页此前一点就崩，
根本打不开，那句冲突提示也就没人看到过。

直尺改用 `Ctrl+M`（与历史上「同步标尺」的键位一致）。

冲突提示本身也修了：原来按 id 去重，A 与 B 相撞会报两遍
（「A 与 B」+「B 与 A」），看着像两处冲突。改成按**冲突组**去重。

### 测试：补上「每一页都能打开」这块空白

新增 `tests/tst_pages.cpp`（9 条）。这块覆盖此前**完全不存在** ——
`tst_review_page` 只覆盖人工复核页，其余四页从来没有任何测试打开过，
所以「点一下设置就闪退」能一路活到用户手上，而它其实是个秒级可复现的栈溢出。

| 用例 | 验的是 |
|---|---|
| `everyPageOpens` | 五页逐个打开 |
| `switchingBackAndForthIsStable` | 来回切三轮 —— 崩溃常出现在**第二次**进同一页 |
| `settingsShortcutTableIsPopulated` | 表里有内容、功能名去掉了助记符、可录制行与保留行都归好了类 |
| `editingShortcutFromTheTableIsApplied` | 录制、连改两次、清除绑定都生效 |
| `resettingShortcutsDoesNotRecurse` | 重建表格两次不爆栈（直接调 `reloadShortcuts`，绕开离屏下会挂住的确认框） |
| `factoryShortcutsHaveNoConflicts` | **出厂默认值之间不许撞键** —— 就是这条抓到 `R` |
| `saveSettingsPageScreenshot` | 截图供人工核对 |

`factoryShortcutsHaveNoConflicts` 做过变异验证：把直尺改回 `R`，用例立刻
失败并打印出冲突的键与双方名字。

### 遗留（已记入待完善清单）

快捷键表在设置页最底部，要滚动才看得到。将来分组多了会更难找 ——
可以给设置页加个左侧目录或页内搜索。

---

## [术语统一] 「复核台」「人工复查」→「人工复核」 — 1.0.0

同一个页面在两个地方叫两个名字：左侧导航里叫「复核台」，「智能评片」页的
入口按钮叫「人工复查」。用户点「人工复查」进来，抬头看到的却是「复核台」——
会怀疑自己是不是点错了地方。

现在两处都叫**人工复核**。改动范围：

| 位置 | 改前 | 改后 |
|---|---|---|
| 左侧导航项 | 复核台 | 人工复核 |
| 智能评片页的入口按钮 | 人工复查 | 人工复核 |
| 历史任务页的入口按钮 | 去复查 | 人工复核 |
| 评片建议文案 | （可在人工复查页调整） | （可在人工复核页调整） |
| 「关于」对话框 | 单机版焊缝智能评片与人工复查工具 | …与人工复核工具 |
| 全部注释 / README / 待完善清单 / 本文件 | 复核台、人工复查 | 人工复核 |

⚠️ 两个按钮都改成与页面**同名**。它们去的是同一个地方，用两个不同的
动词短语（「人工复查」/「去复查」）只会让人以为它们是两件事。

⚠️ C++ 标识符**不动**：`ReviewPage` / `kPageReview` / `gotoReviewImage`
本来就是英文的 "review"，中英两套叫法不必对齐。

⚠️ CHANGELOG 里描述**历史事件**的那条标题保留原名
（「合并「人工复查」与「评片工作台」」）—— 那时它确实叫这个名字，
改掉反而丢信息。

---

## [清理] 删除无用内容 + 两份文档重写 — 1.0.0

### 删掉的「点了没反应」的控件

审计发现三个控件**看着能用、实际没人接**：

| 控件 | 症状 |
|---|---|
| 「主题：深色」勾选框 | `darkThemeChanged` 既无接收者也未持久化，而启动时无条件 `installDark()` |
| 「查看 / 自定义快捷键」按钮 | `shortcutsRequested` 无接收者；左侧「设置」页本来就有完整的快捷键表 |
| 「标注列表」 | `setAnnotationLabels()` 全项目只有一处调用且传空表；`annotationSelected` 无接收者 |

一个不起作用的开关比没有开关更糟：用户会以为自己切过主题 / 点过按钮了。
三者连同各自的信号、访问器，以及只服务于它们的 `QListWidget` / `QCheckBox`
成员一并删除。

### 删掉的死声明

`TagViewerDialog::setSummary`、`DefectPanel::toDataSpace`、`HistoryPage::reloadTable`
—— 三个**只有声明、没有实现、也没有调用**的函数。
编译器抓不到（`-Wunused` 只覆盖静态函数），链接器也不报错（根本没人引用）。

### 删掉的不可达实现

- `PropertyPanel::standards()`、`UiSettings::defaultPixelSpacingFallback()` —— 无调用点；
- `Theme::Light` / `lightPalette()` / `lightStyleSheet()` / `installLight()` ——
  浅色主题**没有任何路径能到达**（主题勾选框已删，而启动时无条件深色）。
  配色在仓库内的 Prompt §七 有记录，重做时按需取回；见「待完善清单」A 类。

### 仓库级

- 删除根目录 5 张测试截图（`review_page*.png` / `canvas_handles*.png`），
  并在 `.gitignore` 里补上规则 —— 它们每次跑测试都会重新生成；
- 删除空的 `docs/` 与 `third_party/`（后者本就已 gitignore）。

### 文档

- **`README.md` 重写**。它是十来次增量编辑堆出来的，结构已经跟着改动走形
  （布局章节还在说三栏）。现在按「上手 → 构建 → 打包 → 目录 → 版本约束 →
  DR 子系统（定位 / 布局 / 进入方式 / 工具栏 / 框的编辑 / 导入导出 / 分层 /
  多语言 / 快捷键 / 强制约定）」重排，并把「踩过坑的约定」单列一节。
- **`待完善清单.md` 新建**。按「能不能用」分：

  | 类 | 内容 |
  |---|---|
  | A | 已决定不做（与 Prompt 的差异，标了理由，别随手加回来） |
  | B | 待完成（按优先级，含建议做法） |
  | C | 已知限制（能用但有边界） |
  | D | 技术债 |
  | E | 发版前要做 |

  与 CHANGELOG 的分工：那边写「做成了什么样、为什么」，这边写「还没做」。

### 顺带核实到的两件事（已写进清单）

- Prompt §六 的性能指标**没有全部达标**：没有 LRU 图像缓存（要求同时缓存
  ≤ 5 张）、缩放没有防抖（要求滚轮停止后 100ms 再全分辨率重绘，现在每次滚轮
  都重建贴图）；W/L 拖拽工具已删除，那条 60fps 指标的实际影响变小。
- `tst_review_page` 里仍有 8 处用真实用户目录（`AppPaths::create()`），会在
  开发机上留数据。新用例已改用 `QTemporaryDir`，老的那几条待换。

---

## [导出入口统一] — 1.0.0

### 变更

**导出只剩一个入口**：人工复核的「另存为」——一次写出**图片（PNG / JPEG /
BMP / TIFF）+ 同名标注 JSON**。

删掉的：

| 位置 | 原行为 |
|---|---|
| 智能评片页的「导出 labelme JSON」按钮 | 只导 JSON，不导图 |
| `DetectionPage::exportCurrent()` | 同上（一并删除实现，不只删按钮） |
| `MainWindow` 菜单项「导出当前标注为 labelme JSON(&E)…」的**检测页退路** | 人工复核没打开影像时退回检测页；那条退路也只导 JSON |

### 为什么必须统一

两个入口**同名不同物**：菜单项叫「导出 labelme JSON」，但在人工复核里它会
走「另存为」（图 + JSON），在检测页里它只导 JSON。用户拿到哪一份，全看
当时停在哪个页面上 —— 这类重复入口比没有入口更糟，因为用户会**以为
自己知道**导出了什么。

菜单项本身保留（`Ctrl+E` 是标准位置），但：

- 文案改成「另存为图片 + 标注 JSON(&E)…」，与它实际做的事一致；
- objectName 从 `ExportLabelme` 改成 `SaveAsImage`；
- 函数 `exportCurrentLabelme()` → `saveAs()`。

⚠️ 文案写错比没有入口更糟：用户在菜单里点「导出 labelme JSON」，拿到
一张 PNG + 一份 JSON，而他会以为自己只导出了标注。

### 顺带修正两处与实际不符的提示

| 位置 | 原文案 | 现文案 |
|---|---|---|
| `DefectPanel` 的「导出」按钮 tooltip | 把当前影像的缺陷导出为 **labelme JSON** | 导出当前影像（PNG / JPEG / BMP / TIFF）并附一份同名标注 JSON |
| `detection_page.h` 的悬空文档注释 | 描述一个已删除的函数 | 删除 |

### 测试

`tst_review_page` 新增 `exportHasASingleEntryPoint`：

1. 遍历智能评片页的**所有** `QPushButton`，断言没有一个是「导出」——
   防的是「以后又往某个页面加回一个导出按钮」；
2. 菜单项文案里不能出现 `labelme`，且必须提到 `JSON`；
3. 没打开影像时点它不能崩。

第 2 条做过变异验证：把文案改回「导出当前标注为 labelme JSON(&E)...」，
用例立刻失败并打印出那句文案。

---

## [人工复核] 属性面板移到右侧 — 1.0.0

布局左右对调：

| | 左（自适应） | 右（~380px） |
|---|---|---|
| | ImageCanvas<br>16bit + W/L + 标尺 + 缺陷叠加框 | PropertyPanel<br>缺陷复核 / 评片信息 / 图片工具 / 设置 |

`QSplitter` 里的两栏顺序对调，拉伸因子跟着换（画布 1、面板 0）——
不改拉伸因子的话，对调之后**固定宽度会落到画布头上**，窗口一拉画布
反而被压缩。

### 顺带清掉一批指向「左栏」的文案

布局一改，凡是写死方位的提示语都会变成误导：

| 位置 | 改前 | 改后 |
|---|---|---|
| 标定提示 | 请在**左栏**「缺陷复核」页点击「间距标定」 | 请在**右栏**… |
| `ToolBarBuilder` 注释 | 用户在**左栏面板**的备注框里按 Ctrl+R | 用户在**属性面板**的… |
| `ShortcutManager` 注释 | 「在**左栏**备注框里按 Ctrl+R」 | 「在**属性面板**的备注框里…」 |
| `ImageCanvas` 注释 | 画布失焦（用户去点**左栏**） | 用户去点**属性面板** |

⚠️ 注释里也要改。注释写错方位不会影响运行，但下一次改布局的人会照着
它去理解代码 —— 而它已经在说反了。

### 测试

`columnsFollowSpecifiedOrder` 断言对调：画布必须在 `splitter` 的
**下标 0**、属性面板在**下标 1**。栏数仍然是 2（第三栏的列表已在前一条
里删除）。

`saveScreenshotForManualReview` 从「截一张空页面」改成「造一张真图 +
两个缺陷，悬停出缩放把手再截」—— 空状态截图由
`saveEmptyStateScreenshot` 负责，两张验的是不同的事；只截空的话
叠加框、把手、缺陷表全是空的，等于什么都没验。

---

## [人工复核] 去掉自带的选片列表 — 1.0.0

### 变更

人工复核从**三栏**减到**两栏**：属性面板（左）+ 画布（右）。第三栏
「复核影像」列表（~300px）整栏删除，`ui/review/ImageListPanel.{h,cpp}`
一并删除。

### 理由

人工复核**不是选片入口**。影像由上游页面带进来：

| 来源 | 入口 |
|---|---|
| 「智能评片」页的检测结果 | `MainWindow::gotoReviewImage(imageId)` |
| 「历史任务」页的记录 | 同上 |

页内再放一份列表等于同一个动作有了**三个**入口，而那一栏会一直占着
300px 把画布挤窄（4096px 的片子少看一圈）。删掉之后画布宽度增加约 300px。

### 两种进入方式

| 方式 | 行为 |
|---|---|
| 上游页面带 imageId 跳进来 | 直接载入那张影像 |
| 直接点左侧导航「人工复核」 | **什么都不显示**，画布与面板都给「下一步该去哪」的提示 |

⚠️ 这两条路径**都走 `gotoPage`**，所以必须显式区分，否则跳转会立刻被
当成「直接打开」清空 —— 表现是「点了复核但一片空白」。用
`MainWindow::reviewImageRequested_` 区分，且该标志**必须在 `gotoPage()`
之前**置位（`gotoPage` 会同步触发 `onPageChanged` 把它读走）。

清空上下文时会连 `DefectPanel`、属性面板读数、叠加框一起清 —— 只清
imageId 的话，用户看到的是**上一张**的缺陷框与等级，会以为自己点错了
片子；更糟的是随后的编辑会写到上一张的头上。

### 提示语不再指向已删除的控件

「请先在右侧选择影像」「请从影像列表中选择一张」这类文案在列表删掉
之后变成了误导。全部改为指向上游页面，并且**由页面注入**而不再写死
在画布/面板里：

- `ImageCanvas::setEmptyHint()` —— 画布不知道用户从哪进来，兜底只写
  「未载入影像」；
- `DefectPanel`、状态栏各自给对应的话术。

> 这类「提示语指向一个已经不存在的控件」的文案，是改布局时最容易漏的
> 一类残留 —— 界面看起来正常，只是每一句都在把用户往错的方向指。

### 顺带修掉一个会**崩溃**的既有缺陷

`ReviewImageLoader::waitForFinished()` 在析构时轮询 `busy_` 并调
`QCoreApplication::processEvents()`，本意是「让 finished 信号别堆到
析构之后」。**效果正相反**：`processEvents` 会当场派发 finished，
回调一路跑进已经开始析构的 `ReviewPage` 与它的父窗口 `MainWindow`。

崩溃栈：

```
~ReviewPage → ~ReviewImageLoader → waitForFinished
  → rawReady → statusMessage → MainWindow::buildUi 的 lambda → SIGSEGV
```

触发条件很日常：**在影像还在后台解码时关窗或切页**。之所以一直没暴露，
是因为它依赖解码与析构的时序竞争 —— 空跑测试通常躲过去了，而加了
「先跑英文用例」这类改变时序的操作后会稳定复现。

修法是「先作废 + 断开，再等」：

1. 作废令牌（万一还有别的路径能派发，回调会自己丢弃结果）；
2. 逐个 `disconnect(this)` —— **连接不会因为父对象析构而自动失效**，
   触发时仍会调到已析构的 `this`；
3. `watcher->waitForFinished()` 等解码真的结束（不能用轮询 `busy_`：
   上面已经断开，它永远不会被置回 false，会死循环）。

顺带把 watcher 用一个显式列表跟踪，替代 `findChildren<QFutureWatcher<RawImage>*>()`
—— 那个模板要求类型参数带 `Q_OBJECT`，而 `RawImage` 只是个结构体，
编译不过。

### 测试

`tst_review_page` 新增 3 条：

| 用例 | 验的是 |
|---|---|
| `columnsFollowSpecifiedOrder`（改） | 栏数必须是 **2**，属性面板在左、画布在右 |
| `directNavigationShowsNothing` | 先经上游载入一张 → 切走 → 直接点导航回来，上下文必须清空 |
| `jumpingWithImageLoadsThatImage` | 带 imageId 跳到人工复核 → 载入那张、索引页跟着切；连着跳第二张也生效 |

后两条是**一对**：只测其中一条都会漏 —— 只测跳转，「直接打开清空」没验；
只测直接打开，「跳转被误清」没验。

---

## [人工复核] 缺陷框可直接拖动与缩放 — 1.0.0

AI 检出的框不再只能看：鼠标移到框上即可拖动，移到角或边上即可改大小。

### 交互

| 鼠标位置 | 光标 | 按下后 |
|---|---|---|
| 框内部 | 四向移动 | 整框平移 |
| 框的 4 个**角** | 斜向双向 | 同时改两个方向 |
| 框的 4 条**边**（中点） | 单向 | 只改那一个方向 |
| 框外空白 | 箭头 | 拖出新的框（原有行为） |

- **不必先点一下选中**：鼠标直接移上去就能拖、就能抓角。悬停的框会
  自动冒把手。
- 把手画在**视口坐标系**里，尺寸是**屏幕像素**、不随缩放变 ——
  否则放大到 8× 时把手小到看不见，缩到 0.1× 时又大到盖住整张图。
- 拖动 / 缩放共用一条橡皮筋预览，屏幕上看到的矩形就是松手后落库的那个。

### 审计

缩放**不复用**「移动」的信号，而是新增 `overlayResized`，写进变更历史
的理由是「画布拖拽调整框大小」——与「画布拖拽校正框位置」区分开。

理由：这两件事的含义完全不同。移动是**校正 AI 的定位**；改大小往往
意味着 **AI 只框住了缺陷的一部分**。合并成一个信号后，变更历史里
两种动作长得一模一样，事后复盘时看不出当时到底在纠正什么。

### 防错

| 情形 | 处理 |
|---|---|
| 把手拖过对边 | **逐边钳制**到最小 2px，而不是「算出负宽高再 normalized()」——后者会让框在手越过对边时突然翻面，用户看到框「跳」到另一侧 |
| 连续缩放 | 全程以**按下那一刻**的矩形为基准重算。以「上一次的结果」为基准会累积漂移，拖十下之后框就飞了而每一下只动一点点 |
| 软删的框 | 不给把手、不给「可拖」光标 —— 拖一条已删除的记录没有意义，写回时还会被 `DefectPanel` 拒绝，表现为「拖了但没反应」 |
| 悬停的框被删掉 | `hoveredOverlay_` 跟着钳位。留着的话下标会指向**别的**框，用户一点就改到了不相干的那个 |
| 换图 | 清掉悬停与进行中的编辑状态 |

### 测试

`tst_dr_gui` 新增 10 条：悬停光标、四个角与四条边各自的光标方向、
拖内部＝平移（尺寸不变）、拖角＝对角不动、拖边＝只改一个轴、越过对边
被钳制、往返十次不漂移、软删框无把手、悬停下标钳位，外加一张把手截图。

`tst_review_page` 新增 1 条**端到端**：在真实窗口里拖右下角，断言
①数据库里 `x_max/y_max` 变了、`x_min/y_min` 没动；②变更历史里记的是
「调整框大小」。这条做了变异验证 —— 断开页面上的接线它会立刻失败，
而画布级测试对此完全无感。

### 顺带修掉的两个既有缺陷

| 缺陷 | 表现 |
|---|---|
| `editedRect()` 在标志被清掉**之后**才调用 | 它内部就是按 `movingOverlay_` / `activeHandle_` 分支算的，先清后问拿到的是空矩形 —— 表现是「拖了半天，松手什么也没发生」，且不报任何错 |
| `hitTestHandle()` 有兜底而 `handleTargetIndex()` 没有 | 判「有没有目标」用的是后者，于是「鼠标直接移到角上按下」时：把手认出来了，目标却是 -1，分支被跳过，落成「移动整框」。表现是「第一次抓角抓不住，非得先悬停一下」 |

---

## [M3 / M5 / M7 收尾] — 1.0.0

按用户确认的范围：**补剪裁后产品的缺口**，不重建已删的 M4（18 项工具 +
QUndoStack）与 M6（评片说明对话框）。

### M3 — 像素间距校正（Prompt §4.1 第 21 项）

此前「间距标定」只是让用户**敲一个数字**。规格要求的是「在图上拉一条
已知长度的参考线，输入实际 mm 值，反算 mm/pixel」—— 让用户自己心算，
而 mm/pixel 敲错一次，之后所有长度与面积读数都是错的，界面上却完全
看不出来。

新增 `ImageCanvas::beginSpacingCalibration()`：一次性模态（不是 ToolMode），
拖出一条线后回传**像素长度**，由上层弹框问毫米数再换算。

- 画布只报像素数，不报 mm —— 它不知道这条线代表多少毫米。
- 长度 < 5px 一律丢弃：两三个像素之间推不出间距，用户手一抖点一下
  就会得到一个天文数字的 mm/px。
- 换算结果落在 0.005~5 mm/px 之外会**拦下来并提示核对**（DR 平板的
  物理范围），因为最常见的错是把「100mm」输成「10」。
- `Esc` 取消；再点一次按钮也取消（找不到 Esc 时的退路）；**换图自动退出**
  —— 标定线是钉在某一幅影像上的。

### M5 — 评定文档（Prompt §5.7）

新增 `core/review_document.{h,cpp}`：一份**完整评定文档** = 几何 +
评片表单 + 视图状态 + 像素间距 + 每条标注的定量。

设计要点：

- **输出仍是合法 labelme 文件**。评片扩展字段（`imageBitDepth` /
  `pixelSpacing` / `review` / `viewState`，以及 shape 里的
  `id` / `type` / `quantitative` / `quality` / `isRuler`）是**额外**挂在
  旁边的键，`shapes` / `points` / `imageWidth` 这些原生字段一个不少。
  labelme 打得开，我们的 `readLabelme()` 也照常读得出框。
- **容错加载**（Prompt §5.7 明确要求「缺字段要能容错加载并给警告，
  不能崩」）：版本不符按兼容模式加载、缺 id 临时补号、坏标注跳过**并
  报出条数**、非法像素间距与缩放回落默认值。每一条都写进
  `warnings`，由「载入评定信息」弹给用户看。
- **写盘原子**：先写 `.part` 再改名，图片成功才写 JSON（反过来会
  出现「有 JSON 没图」）。
- **视图状态入档**：评审结论与「当时看到的窗宽窗位」是绑定的，
  只留一堆框，三个月后回看不知道当时在什么灰度下判的。

⚠️ **写进 JSON 的值一律是稳定值，不是译文**。`verdict` 存的是
`core/rules.h` 里的中文常量 —— 否则同一张片子中文界面导出写「合格」、
英文界面导出写 "Pass"，两份档案没法比。

「载入评定信息」现在走两条路径：先试完整评定文档，读不到 shapes 再
退回 labelme 最小集。只用前者会读不了外部标注，只用后者会丢掉自己
写出去的表单。

### M7 — 多语言（Prompt §3.4 设置页 / §八）

源语言是**中文**（文案直接写在 `tr(...)` 里），因此 zh-CN 不需要翻译
文件，只有 zh-TW 与 en 需要。

| 件 | 说明 |
|---|---|
| `src/app/language.{h,cpp}` | 语言读写 + `QTranslator` 安装 |
| `translations/weldinspector_zh_TW.ts` | 繁体，OpenCC `s2twp` 机械转换 |
| `translations/weldinspector_en.ts` | 英文，逐条手译（含术语表） |
| `CMakeLists.txt` | `lrelease` 编译 .qm；`--target translations` 重新提取 |

- 切换语言**要求重启**，且明确提示。Qt 的运行时翻译要求每个控件在
  `LanguageChange` 里 `retranslateUi()`，而本项目的界面大量在构造期
  拼接字符串；补一套热切换逻辑的收益只是「少点一次重启」。
- 找不到 .qm **不弹框、不中止**，只写日志 —— 翻译文件缺失是打包问题，
  不该让程序起不来。
- 不依赖 `Qt6LinguistTools` 的 CMake 包（Arch 的 qt6-base 不带它），
  用 `find_program` 直接找 `lupdate` / `lrelease`，找不到就优雅降级。
  **并校验版本与 Qt 一致** —— 5.x 的 lrelease 编 6.x 的 .ts 会静默产出
  读不出来的 .qm，表现为「切了语言没反应」。

同时把**人工复核核心面板**（DefectPanel / ImageListPanel / 主窗口导航与
菜单 / 状态栏）从 `QStringLiteral` 改为 `tr()`。管理页（模型 / 规则 /
历史 / 日志）仍是中文 —— 那要先把它们的 `QStringLiteral` 全改掉，
记在已知限制里。

### M7 — 快捷键自定义（Prompt §4.3 / §八）

新增 `src/ui/shortcut_manager.{h,cpp}` + 设置页的「快捷键」分组。

- 每个可自定义动作有**稳定的 ASCII id**（`QAction::objectName`）。
  ⚠️ 绝不能用 `text` 当键：text 可翻译，切一次语言所有设置就失效。
- 记录**出厂默认**并在改之前抓取，「恢复全部默认」才有依据。
- **检出冲突并标红**。Qt 对同键多动作不报错，只是其中一个永远不触发，
  用户只会觉得「这个按钮坏了」。
- `Esc` / 空格 / 方向键 / `Tab` / 回车**锁定不可改** —— 它们都是退路，
  改掉之后模态状态退不出来、列表没法用键盘走。
- 与出厂默认相同的项不写进设置文件，免得以后发布新默认值时老用户
  被旧值钉住。

### M7 — 设置持久化（Prompt §3.4）

新增 `src/app/ui_settings.{h,cpp}`。主题 / 默认像素间距 / 十字光标 /
标尺同步这四项此前**完全没持久化**，每次启动都回出厂值。

读取时做范围校验：设置文件可以被手改，也可能被旧版本写坏，读出
负数间距会让所有 mm 读数静默算错。

### 端到端验证

| 用例 | 验的是 |
|---|---|
| `review_document`（18 条） | **save→load 逐字段相等**（M5 验收）；两代往返不漂移；输出仍可被 `readLabelme` 读；缺字段/坏标注/非法间距全部容错并告警 |
| `dr_gui` × 4（间距标定） | 量出的像素数与拖拽一致；<5px 被拒；`Esc` / 换图取消 |
| `dr_gui` × 3（图标） | 每个字形非空白、可区分、跟随主题换色 |
| `tools` × 5（快捷键） | id 稳定性；保留键锁死；冲突检出；出厂默认不被覆盖；设置往返 |
| `tools` × 5（多语言） | 代码⇄显示名可逆；默认 zh-CN；**从 .qm 真查出译文**；缺翻译文件不回崩 |
| `dr_gui`（等级稳定性） | 等级下拉的 userData 是落库值，不是译文 |
| `review_page`（英文渲染） | 建出真实窗口，断言工具栏/导航/面板**渲染出来的是英文** |

最后一条是 key：前面几条只证明「.ts 里有译文、`translate()` 查得到」，
而 `translate()` 查得到、控件却因为 **context 不匹配**显示中文是完全
可能的 —— 这个坑本次踩了两次，见下。

### 踩到的坑（都已修，且加了守门测试）

| 坑 | 表现 |
|---|---|
| `lupdate` 处理不了 C++17 的 `namespace weld::dr {` | 它给出裸类名 `PropertyPanel`，而运行期 `tr()` 用的是 `weld::dr::PropertyPanel`。两边对不上时 .ts 里译文齐全、编译运行全绿，只是**工具栏是英文、属性面板还是中文**。修法：翻译脚本按映射表限定 context |
| `QTranslator::load()` 被调了两次 | 第二次返回 false。把返回值直接接进 `if` 就会出现「第一次明明成功、整体判失败」 |
| 语言代码 `zh-TW` vs 文件名 `zh_TW` | Qt 的翻译文件名约定用下划线。不换的话**英文能切、繁体切不了** |
| 状态徽标 / 等级下拉直接拿 `currentText()` 当值 | 切英文后 `quality_grade` 会写成 "Pass"，历史数据当场分成两套 |
| 英文文案比中文长 40%~70% | 按钮被截成「ve Chang」「» False Po」，面板宽度 340→380 并缩短按钮文案 |

---

## [单行工具栏 + 程序化图标 + 旋转回归] — 1.0.0

### 一行放下

两行合并成一行，13 项：

| 分组 | 动作 |
|---|---|
| 看图 | 自适应大小、恢复原图 |
| 调图 | 增加对比度、降低对比度、正负片、左右翻转、逆时针旋转 90°、顺时针旋转 90° |
| 画布操作 | 拖动画布、框选区域、直尺（开关） |
| 导出与元数据 | DICOM 图元数据、另存为 |

13 个 24px 图标 + 3 个分组间隔约 420px，一行完全放得下。留两行会让画布
白白少一行高度。

### 旋转回归

上一轮裁剪时误删了「逆时针旋转 90°」「顺时针旋转 90°」（用户只提到
「左右翻转」，但实际要的是旋转）。现已加回，接到 `ImageCanvas::rotateQuarter()`。

⚠️ 旋转槽里**不重复**同步 `DefectPanel` 的变换量：画布在 `rotateQuarter()`
里已经重排像素、映射叠加框，并发出 `overlaysTransformed` —— 那个信号由
`onCanvasOverlaysTransformed` 接手。两处都做等于把同一件事做两遍，而两份
代码一旦不同步就会出现「框动了两遍」。

### 图标改为程序化绘制

新增 `dr/ui/IconFactory.{h,cpp}`：13 个图标用 QPainter 在 24×24 逻辑网格上
画出来，按输出尺寸等比缩放。

**为什么不用 `QStyle::standardIcon()`**：那是通用系统图标，此前出现过
「用『上一页箭头』当水平镜像」「用『重置对话框』当自适应大小」这类
图标与功能对不上的情况。评审员只能靠 hover 提示才知道按钮干什么，
图标就白放了。

**为什么不放 .svg / .png**：引外部资源要连带一套 .qrc + 安装路径 +
高 DPI 多倍图 + 主题双色，而这个工具栏只有 13 个图标。程序化绘制的
额外好处是**跟着当前调色板自动换色** —— 颜色从 `parent->palette()` 取，
切到浅色主题时图标自动变深，不会出现「浅灰图标画在近白按钮上」的
整排空白按钮（这种问题在深色主题下完全看不出来）。

| 字形 | 画法 |
|---|---|
| 自适应大小 | 四个 L 形取景角标 + 中心矩形 |
| 恢复原图 | 整圈回旋箭头 |
| 增加 / 降低对比度 | 半黑圆 + ＋／−（刻意与圆留空隙，贴着画会连成一个 Q） |
| 正负片 | 对角分色的方块 |
| 左右翻转 | 竖虚线轴 + 左右相向三角 |
| 旋转（顺 / 逆） | 圆弧箭头 + **中心方框** |
| DICOM 图元数据 | 吊牌（带孔） |
| 另存为 | 向下箭头 + 托盘 |
| 拖动画布 | 四向十字箭头 |
| 框选区域 | 虚线框 + 起手十字 |
| 直尺 | 带长短交替刻度的尺身 |

⚠️ 旋转图标中心的小方框不是装饰：圆弧箭头这个形状同时被「恢复原图」
用着，单看一个 C 形箭头分不出「重置视图」和「旋转图片」，而这两个
按钮的后果完全不同（前者会丢窗宽窗位，后者不会）。加一个被旋转的
**矩形**是旋转类图标的通行画法：有矩形 = 转的是图像，没矩形 = 转的是视图。

### 测试

`tests/tst_dr_gui.cpp` 新增 3 条：

| 用例 | 验的是 |
|---|---|
| `everyGlyphRendersSomething` | 每个字形在 16 / 24 / 32 三个尺寸下都画出 > 12 个不透明像素 —— 防的是「往枚举里加了字形却忘了加 switch 分支」，那种情况编译通过、图标是一张全透明空白图 |
| `glyphsAreDistinct` | 13 个字形的像素指纹至少 10 种 —— 防复制粘贴时几个动作共用同一个图标（对比度加减只差一个 ±，本就是对，所以不要求全不同） |
| `iconIsThemedNotHardcoded` | 换颜色图标要跟着变；`Disabled` 状态的不透明度必须明显低于 `Normal`（单色线稿若只给 Normal，Qt 的去饱和与 Normal 几乎没差别，用户看不出按钮被禁用） |

`tests/tst_tools.cpp` 的 `rulerIsNotAModeTool` 相应改为单行、数量 10 + 3 = 13，
并新增「13 个动作的图标互不相同且非空白」的断言。

`tests/tst_review_page.cpp`：工具栏数量 2 → 1，顺序断言改为「工具栏 → 三栏」。

---

## [工具栏裁剪 + 另存为图片] — 1.0.0

### 定位

工具栏**只保留评审员真正会用的 11 项**，从 47 项（27 + 20）砍到 11 项
（8 + 3）。这不是「做得少了」，而是原先把 Prompt 表格里的每一项都实现
出来了 —— 47 个 24px 图标加间隔要占 1200px 以上，在 1280 宽的屏幕上
会把右栏「影像列表」整列挤出可视区；而且留在工具栏上的每一个按钮都在
向用户索要注意力，36 个用不上的按钮把 11 个真正有用的稀释掉了。

| | 保留 |
|---|---|
| 第一行（看图 / 调图 / 导出） | 自适应大小、恢复原图、增加对比度、降低对比度、正负片、左右翻转、DICOM 图元数据、另存为 |
| 第二行（画布操作） | 直尺（开关）、拖动画布、框选区域 |

### 删除（36 项）

- **缩放类**：放大、缩小、图像缩放、底片尺寸、自适应宽度
  （保留「自适应大小」与滚轮缩放即可）。
- **亮度类**：增加亮度、降低亮度（对比度已够用，两者并存反而让人犹豫该拖哪个）。
- **几何类**：垂直镜像、逆时针 / 顺时针旋转 90°。
- **游标类**：游标初级 / 中级 / 高级。
- **测量类**：放大镜、长度、圆形标尺、吸管、电子黑度计、范围电子黑度计、局部窗宽窗位。
- **窗宽窗位工具**：拖拽改 W/L、双击复位。
- **评定类**：10×10 / 10×20 / 10×30 评定框、未检出缺陷 / 无法评定。
- **复核动作**：橡皮擦、删除全部、删除全部标尺、撤销、重做、上一张、下一张。
  缺陷的增删改**全部**在左栏「缺陷复核」页的按钮上，不受影响。
- **评定文件**：载入评定信息、保存评定（并入「另存为」）。

「框选区域」按用户确认，就是原来的「评定框」（拖出矩形补录漏检）。

### 新增：另存为图片 + JSON

`onExportAs()` + `dr/io/ImageExporter.{h,cpp}`：

- 格式由用户在文件对话框的**过滤器**里选：PNG / JPEG / BMP / TIFF。
  不再追问「要不要 16bit」—— 多一个对话框就多一次犹豫。
- 图片与**同名 labelme JSON** 一起写出，坐标取数据层坐标（能与原 DICOM 对齐）。
- **8bit 输出必过 LUT**。早先若直接取高 8 位，导出的图与屏幕上看到的
  完全不同，而用户是照着屏幕判读的。
- **TIFF 走 16bit 归档路径**：逐行拷贝原始像素值，不做 VOI 归一化，
  别的软件能按同样的值重算黑度。JPEG / BMP 强制 8bit
  （QImageWriter 会静默降位，用户会以为存了原图）。
- 先写 `.part` 再改名：写到一半失败不会留下半张图，也不会出现
  「有 JSON 没图」。
- 原图未解码完成（还在用压缩预览占位）时**拒绝导出**并说明原因 ——
  宁可拒绝，也不给一张与标注对不上的图。

### 顺带修掉

| 项 | 说明 |
|---|---|
| 属性面板「黑度读数」行 | 电子黑度计已移除，该行再也不会有读数。改名为「黑度可用性」，显示间距是否已标定 —— 这正是它现在唯一会写的内容 |
| `Theme::Canvas::kMeasure` | 测量工具删除后成为未使用常量 |

### 同步删除的死代码

删按钮的同时删掉它们背后**永远选不到**的实现，避免枚举/信号谎报能力：

- `ImageCanvas::ToolMode` 从 11 个取值减到 3 个（`kInspect` / `kDraw` / `kPan`）。
- `ImageCanvas` 移除：放大镜渲染与光标贴图、局部 W/L（`applyLocalWindowLevel`）、
  测量落点预览、十字光标的中级/高级样式与读数气泡、
  `setMagnifierZoom` / `setCrosshairStyle` / `modeUsesRegion`。
- `ImageCanvas` 移除 6 个已无接收者的信号：
  `windowLevelDoubleClicked` / `windowLevelChanged` / `eraseRequested` /
  `probeRequested` / `densityRegionRequested` / `lengthMeasured` /
  `localWindowLevelRequested`。
- 整体删除 `ui/review/ReviewCommands.{h,cpp}`（撤销栈）与
  `dr/ui/ReviewDialog.{h,cpp}`（评片说明对话框；它唯一的入口是已删的
  「未检出缺陷 / 无法评定」）。连带移除 `Repository::purgeDefect`
  与 `DefectPanel` 的一组按 id 定位的写库原语。
- `dr/ui/FileTreePanel` 等三组残留文件在上一轮已删。

⚠️ **保留** `dr/core/Densitometer`：那是 core 层算法，与 UI 无关，
有独立单测；将来恢复电子黑度计只需重接一个按钮。

### 测试

`tests/tst_tools.cpp` 随之调整：删掉针对已移除能力的用例
（橡皮擦、放大镜、局部 W/L ×3、长度），补上导出器的 8 条：

| 用例 | 验的是 |
|---|---|
| `formatIsInferredFromExtension` | 扩展名 → 格式映射，认不出时**不改写出参** |
| `displayImageGoesThroughLut` | 对比 LUT 前后动态范围，证明没走 `raw >> 8` |
| `displayImageBurnsOverlaysAtImageEdges` | 贴左上角的标签被推回图内，不被裁掉 |
| `gray16KeepsOriginalPixelValues` | 16bit 导出**逐点相等**，没经过 8bit 中转 |
| `exportWritesBothImageAndJson` | 图片能读回、尺寸一致；JSON 经 `readLabelme` 闭环坐标一致；扩展名自动补 / 覆盖 |
| `exportRefusesNullImage` | 空图 / 空路径被拒，且**不留任何文件** |
| `exportOverwritesExistingFiles` | 二次导出真的覆盖，且不留 `.part` 残骸 |
| `exportLeavesNoPartialFileOnFailure` | 目标目录不存在时失败，无半成品 |
| `rulerIsNotAModeTool` | 直尺是可勾选开关、不进互斥组；动作数 8 + 3 |

`tests/tst_review_page.cpp` 同步为 8 + 3，并显式断言直尺不在互斥组里。

---

## [工具系统 + 撤销/重做 + 测量工具] — 1.0.0

这一批把工具栏剩余的 15 个动作全部接通：**47/47 全部有实现**，
不再有「建了但什么也不做」的动作。

### 交互类（此前完全没接线）

| 能力 | 实现 |
|---|---|
| 拖动 AI 框纠正位置 | `ImageCanvas::overlayMoved` → `DefectPanel::moveDefect` → Repository |
| 橡皮擦 | `ToolMode::kErase`，命中即软删 |
| 删除全部 | 合成**一条**撤销命令，按一次 Ctrl+Z 全部回来 |
| 翻页（上一张 / 下一张） | 翻页前先 `commitPendingEdits()`，改完立刻翻页不丢 |
| 游标初级 / 中级 / 高级 | 细十字 / 粗十字+中心断口 / 带实时灰度读数气泡 |
| DICOM Tag 信息 | 新增 `dr/ui/TagViewerDialog.{h,cpp}`，按 Group 分组树 + 搜索 + 复制 |
| 像素间距校正 | 与缺陷表的「标定」按钮同一条路径 |
| 载入评定信息 | 复用 import 路径 |
| 撤销 / 重做 | 新增 `QUndoStack`（见下） |

### 测量工具

| 工具 | 实现 |
|---|---|
| 吸管 | 单点读灰度 + 黑度 |
| 电子黑度计 | 单点黑度；**首次点击作为基准打点**（手持式 DR 黑度计用法） |
| 范围电子黑度计 | ROI 内均值 / 最大 / 最小 / 标准差 |
| 长度 | 两点测长，各向异性像素间距取几何平均 |
| 局部窗宽窗位 | ROI 直方图 2%~98% 分位拉伸 |
| 放大镜 | 圆形镜筒（`render()` 取 scene，非 `grab()`），2×~8×，靠边自动挪回视口 |

### 撤销 / 重做

新增 `ui/review/ReviewCommands.{h,cpp}`。关键设计：

- **命令走写库路径，不是内存逆操作**。人工复核的每一步都必须落库并进
  审计链（`defect_change_log` 在 schema.sql 里有只允许 INSERT 的触发器）。
  只在内存里撤销的话，用户一关程序，撤销过的改动会以数据库里的状态复活。
- **按 `result_id` 定位，不按下标**。回放时下标会因中途增删而整体错位，
  按下标回放会把改动打到别的缺陷头上，而现场完全看不出来。
- **切图清空栈**。跨图撤销没有意义。
- 「删除全部」合成**一条**命令；补录漏检的撤销是**物理删除**
  （新增 `Repository::purgeDefect`），库里不留「从未存在过」的行，
  审计日志故意保留。
- 刷新走 `QUndoStack::indexChanged`（净位移后一次），不是逐命令刷新 ——
  连按 10 次 Ctrl+Z 时界面不会跟着抖。

新增测试 `tests/tst_tools.cpp`（21 项），其中 `hundredUndosReturnToInitialState`
覆盖 Prompt §5.6 的硬性要求：**连续 100 次撤销后逐字段比对，必须回到数据库
初始状态**。

### 评片说明对话框

新增 `dr/ui/ReviewDialog.{h,cpp}`（Prompt §3.6，字段与顺序固定）：
评片标准 → 定位 → 定性 → 定量（参数 + 测量值 + 单位）→ 质量评级
→ 备注选项 → 备注。

- 评片标准与右侧属性面板**同源**（`PropertyPanel::standards()` 双向绑定），
  两处各写一份候选表的话，改了一处另一处就悄悄对不上了。
- 定量**三要素齐全才算一次测量**：参数下拉总有默认值（「孔径」），
  只判参数非空的话，用户什么都没做也会存下一条「孔径 0 mm」的测量记录 ——
  评片单上白纸黑字写着量过，比「没量」糟糕得多。
- 定位用 `QLineEdit` 而非 `QSpinBox`：定位串可能是 `74.99-75.02` 甚至
  `第 3 区域`，SpinBox 只能填一个数。

### 顺带修掉的既有缺陷

| 缺陷 | 影响 |
|---|---|
| **`DefectPanel::setImage()` 从不设 `imageId_`** | 6 个以 `imageId_ <= 0` 为「无影像」提前返回的函数**静默失效**：刷新缺陷表、判定建议、确认评定、补录漏检全部不落库。界面上一切正常，数据就是没存 |
| **`Densitometer::calibrateFromImage()` 置 `calibrated_ = false`** | Prompt §5.2 的降级策略被写死成不可用：黑度永远返回 NaN，界面永远显示「—」，用户以为是自己操作错了。改为可用 + 新增 `ReferenceSource` 区分「相对值」与「人工打点」 |
| 界面无处可设置黑度计基准 | 人工打点路径完全没接。电子黑度计工具下**首次点击**即在空曝区打点（与手持式一致），状态栏明说 |
| **`Repository::modifyDefect()` 无法表达「清空等级」** | `optional<int>{nullopt}` 已被「不改这个字段」占用。把「未定级」改成 2 级后**撤销改不回 NULL**，库里永久多出一个谁也没定过的 2 级。新增 `clearSeverityLevel` 参数 |
| `AddDefectCommand::undo()` 后未清 `defectId_` | 物理删除后 id 作废，重做走「改框」分支 → 抛「缺陷 N 不存在」，用户看到一个他从没见过的错误 |
| **`ToolMode` 只有 5 个，且分发形同虚设** | 早先 `mousePressEvent` 内联了一段分发，`ToolMode` 换了不影响行为 —— 无论切到哪个工具行为都一样。现改为 `handleToolPress/Move/Release` 三段式，工具切换会清掉进行中的拖拽（否则松手会按旧工具提交幽灵框） |
| 「网格」三档工具只改 `setOverlayDrawEnabled` | 选与不选行为相同。现在进 if-else 链并给出尺寸提示 |

### 删除的死代码

| 文件 | 原因 |
|---|---|
| `dr/ui/FileTreePanel.{h,cpp}` | 目录扫描功能已删，但文件仍在磁盘上，且 `.cpp` 里有 GDCM 引用 —— 违反「dr/ui 不得引 GDCM」的分层铁律（虽然没进 CMake，下一个人 `grep` 到它就会重新踩坑） |
| `dr/ui/FileEntryListModel.{h,cpp}` | 同上 |
| `dr/ui/ThumbnailCache.{h,cpp}` | 同上 |

`isDicomSuffix()` 从 `dr/io/Loader` 移入 `dr/io/RawDecoder.cpp`（文件级函数）。

### 分层复查（删除死代码后重跑）

```
dr/core + dr/io 引 Widgets      : 0
dr/ui        引 db/             : 0
dr/ui        引 GDCM/DCMTK 头   : 0
```

---

## [人工复核] 合并「人工复核」与「评片工作台」 — 1.0.0

### 定位变更

人工复核**不再是独立的评片软件，而是 AI 检测结果的人工复核环节**。
影像只能来自 `Repository::listImages()`（已入库的检测结果），**不提供**
「导入图片」「打开文件夹评阅」入口 —— 复核的对象必须是已检出的缺陷。

### 布局

原第 6 个「评片工作台」页被删除，并入第 2 页（改名「人工复核」，`kPageCount`
由 6 回到 5）。**属性面板在左、影像列表在右**：

| | 左 | 中 | 右 |
|---|---|---|---|
| 内容 | PropertyPanel（缺陷复核 / 评片信息 / 图片工具 / 设置） | ImageCanvas（16bit + W/L + 标尺 + 叠加框） | ImageListPanel（仅 DB） |

理由：复核的动线是「看着缺陷改属性」—— 手在左、目光在中间；换图是低频动作，
放在右侧且可搜索。

### 新增

- `dr/model/DefectOverlay.{h,cpp}` — 叠加框数据结构（labelme `Shape` 的前身）。
- `dr/ui/canvas/CanvasOverlayItem.{h,cpp}` — QGraphicsItem 渲染器，从
  `ui/image_view.cpp` 的 `paintOverlay` / `labelFits` 移植，**保留标签避让**
  （密集缺陷时不避让的标签会糊成一团）。
- `dr/io/RawDecoder.{h,cpp}` — **16bit 原始灰度解码**。与
  `core/decode.cpp` 的分工写死在文件头：推理路径做 VOI 归一化是**模型契约**，
  一个字都不能改；评片路径必须拿原值，否则黑度计没有意义。
- `dr/core/ImageData::fromQImage()` — 8bit → 16bit 抬升（×257），并回报
  `lossy` 标志。有损输入**必须**被标记，否则黑度计会在压缩图上给出一个
  看起来专业的错误数。
- `ui/review/ImageListPanel.{h,cpp}` — DB 影像列表（状态徽标 + 缺陷数 + 等级）。
- `ui/review/DefectPanel.{h,cpp}` — 从 `ReviewPage::buildSidePanel()` 抽出：
  缺陷表 + 复核操作 + 质量等级。**所有写操作仍走 Repository**。
- `ui/review/DefectFields.{h,cpp}` — 缺陷字段读取 helper（三态语义单点定义）。
- `ui/review/ReviewImageLoader.{h,cpp}` — 预览占位 → 16bit 原值替换。
- `PropertyPanel::insertExternalTab()` — 泛型插槽，**DR 面板不认识缺陷表**
  （`src/dr/` 保持与数据库无关，可整体复用）。

### 删除

| 文件 | 行数 | 原因 |
|---|---|---|
| `dr/ui/FileTreePanel.{h,cpp}` | ~430 | 目录扫描入口，与「只复核 AI 结果」冲突 |
| `dr/ui/FileEntryListModel.{h,cpp}` | ~180 | 同上 |
| `dr/ui/ThumbnailCache.{h,cpp}` | ~230 | 只服务于文件树 |
| `dr/app/ReviewWorkbench.{h,cpp}` | ~420 | 三栏骨架并入 `ReviewPage` |
| `dr/io/Loader.{h,cpp}` | ~50 | 被 `RawDecoder` 取代 |

`ui/image_view.{h,cpp}` **保留** —— `DetectionPage` 仍在用（只读展示）。

### 预览图压缩修复

原设定 `PREVIEW_MAX_BYTES = 2MB` + `PREVIEW_MIN_QUALITY = 50`，对
4096×4096 的射线片意味着压到 q50，焊缝附近的小气孔出现明显块效应 ——
而「定量：孔径 1.2mm」正是在这种图上量的。

| 项 | 旧 | 新 |
|---|---|---|
| 体积上限 | 2 MB | 6 MB |
| 质量下限 | 50 | 70 |
| 降质步长 | 10 | 5 |
| 默认质量 | 90 | 92 |
| 编码 | 一律 RGB888 | 灰度图存**灰度 JPEG** |

灰度存是关键：射线片本来就是灰度的，存 3 通道等于把字节预算摊三份。
q70 灰度 JPEG 的画质优于 q50 RGB JPEG，体积还差不多。代价是单张预览
从 ≤2MB 涨到 ≤6MB（一千张约多占 4GB 磁盘），换来的是占位图基本无可见
压缩痕迹。

**并且定量与黑度永远只用原图**：预览图仅用于占位，`fromQImage` 的 `lossy`
标志会让 UI 明确提示「当前数据不可用于测量」。

### 修复（本次开发中暴露）

- **`ImageCanvas.h` 少一个花括号** —— `namespace weld::dr` 未闭合，
  导致后续所有 include 都落进 `weld::dr` 里，`qtmochelpers.h` 被声明成
  `weld::dr::q20`，moc 编译整片报错。报错信息（`'identity'不是命名空间
  'weld::dr::q20' 中的一个类型名`）完全指不到真正的原因。
- **`DefectOverlay::transformed()` 把反向公式套在 source 坐标上** ——
  叠加框整体偏 90°。尺寸、数量、直方图全都对得上，只有把框叠在像素上看
  才发现。已改为正向映射并加了断言**具体角点归属**的测试（用非正方形框：
  正方形旋转 90° 后与原位重合，映射写错也测不出来）。
- **叠加框与像素的映射方向曾不一致** —— 一个用正向一个用反向。
  现在两者共用同一套定义，并加测试锁住「转 4 圈后叠加框逐字段回到原位」。
- **`defectOverlays()` 返回未映射的那一份** —— 旋转后调用方拿到的是
  「框还在老位置」的结论。改为返回显示坐标，另给 `sourceDefectOverlays()`。
- **`setImage()` 不清叠加框** —— 换一张影像后上一张的缺陷框还在，用户会
  以为 AI 在新图上检出了同样的缺陷。
- **`PropertyPanel::insertTab(负索引, nullptr)` 会静默删掉上一个页签** ——
  现在提前返回 -1。
- **`CanvasOverlayItem::boundingRect()` 漏算标签高度** —— 框贴近画布顶部
  时标签被裁掉，且只在特定位置出现。
- **`CanvasOverlayItem` 标签避让上下文** —— 早先用函数内 `static` +
  `thread_local` 共享，跨画布会互相干扰。改为由 `ImageCanvas` 显式注入
  `OverlayLabelContext`，每帧 `reset()`。
- **`QInputDialog::getDouble` 参数错位** —— 第 7 参是 `bool* ok`，
  传了格式串导致编译失败。
- **`modifyDefect` 的 box 必须与其它字段同批传入** —— 分两次调用会让
  审计日志缺掉坐标差异，事后无法还原谁挪的框。

---

## [人工复核] 修复：工具栏丢失 + 中文乱码 — 1.0.0

### 修复

- **两行工具栏完全不显示** —— 合并重写 `ReviewPage` 时，
  `buildToolBars()` 只拿到 `QToolBar*` 指针就 `setVisible(true)` 返回，
  **从没 `addWidget` 进布局**。控件对象确实存在，所以编译通过、单测全绿，
  界面上却什么都没有。现改为 `buildToolBars()` 返回列表由 `buildUi()`
  加进布局最前面（Prompt §3.1 的顺序：第 1 行 → 第 2 行 → 三栏）。
- **中文常量被 Latin-1 解码成乱码**（全仓库 4 处）—— 源文件是 UTF-8，
  但用 `QString::fromLatin1()` / `QLatin1String()` 取中文字符串常量：

  | 位置 | 症状 |
  |---|---|
  | `ui/review/ImageListPanel.cpp` | 右栏状态徽标显示「å¾å¤æ¸」 |
  | `db/repository.h` `SOURCE_TYPE_DEFAULT` | 乱码**写进数据库** source_type 列 |
  | `core/rules.h` `kGrade*` | 评定结论下拉框全是乱码 |
  | `app/config.h` `kAppName` | 窗口标题与 `--version` 输出乱码 |

  一律改为 `inline const QString X = QStringLiteral("…")`。
  这类 bug **编译与运行都不报错**，只有肉眼能发现。

- **3 个动作没有图标** —— 工具栏上是三个**空白按钮**，用户会以为程序没
  加载完（`QIcon()` 是合法值，无任何警告）。补上系统图标，并在
  `ToolBarBuilder::addAction()` 兜底：传进来的图标为空就用
  `SP_FileDialogDetailedView`。
  ⚠️ 兜底算好后必须传给 `configure()`（它内部会 `setIcon()`），
  否则刚算好的图标会被原始的空 icon 覆盖回去。
- **动作数是 20 而不是 19** —— Prompt 表格 19 行，但「翻页」拆成了
  「上一张 / 下一张」两个独立动作（各有快捷键 PgUp / PgDn，合成一个
  就没法只用一个键）。`ToolActions::count()` 原先硬编码 19，已改 20。
- **人工复核默认页签不是「缺陷复核」** —— `insertTab()` 之后 Qt 会把当前
  页签切到新插入的那个（下标变了内容跟着换），于是打开页面停在
  「评片信息」上。显式 `setCurrentTab(0)`。
- **「像素间距标定」按钮文字被截断** —— 六个字在 ~310px 侧栏里被截成
  「素间距标」，看起来像乱码。标签压到「间距标定」，全称进 ToolTip。
- **空画布提示写死「请在左侧选择文件」** —— 影像列表已经挪到右栏了。
  改成不指方向的「请从影像列表中选择一张」。
- **`src/core/selftest.h` 有 2 处源码字符损坏** —— 注释里混进了 4 个
  U+FFFD 替换字符（「都�」应为「都是」、「或�已被杀软隔离」）。
  早已存在，纯注释不影响功能，但属于源文件编码坏了。

### 新增测试

- `tests/tst_encoding.cpp` —— **中文编码守卫**。静态扫描 `src/`：
  全局收集「值含非 ASCII 的 `const char*` 常量」，再回到**所有**文件里
  搜 `fromLatin1(NAME)` / `QLatin1String(NAME)` 引用。
  ⚠️ 必须全局搜：常量声明在头文件、使用在 .cpp，只在同文件里搜会漏掉
  绝大多数（本仓库 15 处违规里有 9 处是跨文件的）。同时校验源文件本身
  是合法 UTF-8。
- `tests/tst_review_page.cpp` —— **页面级测试**（8 个用例）。存在的理由
  就是上面那个工具栏 bug：断言工具栏「在布局里」「show 后 isVisible」
  「高度 > 0」「动作都挂在对应工具栏上」「每个动作都有图标」，
  以及左右栏顺序（属性面板 < 画布 < 影像列表）与默认页签。
  另含一个把页面存成 PNG 的用例，供**人工**核对配色与观感 ——
  「看起来对」不是可断言的性质，存张图比争论快。

---

## [M1] 骨架 — 1.0.0

### 新增（续）

- 旋转 / 镜像接入 `ImageCanvas`：`rotateQuarter()` / `mirrorHorizontal()` /
  `mirrorVertical()`，工具栏第 12~16 项全部接线可用。

### 修复（DR 内部，续）

- **旋转方向反了** ——
  重建贴图时用 `Geometry::rotateQuarter(target, turns, w, h)` 当逆映射，
  但正向函数里 width/height 每转一次就交换一次，拿已交换的尺寸去调正向函数
  得到的是顺时针而非逆时针。**尺寸照样交换、直方图照样一致**，只有角点能
  暴露 —— 已在 `rebuildTransformedImage()` 里改为直接按下标写死四种情形，
  并补了断言角点归属的测试。
- **`setImage` 丢弃传入的影像** ——
  `sourceImage_ = image;` 之后紧接 `if (image_.isNull())` 检查的是**旧**
  成员。空画布首次载入时 `image_` 仍为空 → 直接 `clearImage()` 返回，
  新影像被整个丢弃；非空画布上则继承上一张的像素间距。
- **`viewToImage` / `imageToView` 未算滚动偏移**（见上）。
- **缩放锚点补偿无效**（见上）。

### 新增

**core 层（纯逻辑，不依赖 Widgets，可 headless 单测）**

- `dr/core/ImageData` — 16bit 灰度影像容器。保留原始灰度（推理路径的
  `core/decode` 输出 8bit RGB，评片需要真值，两者不可互相替代）。
  惰性直方图 + 分位数统计，用于推导默认 W/L。
- `dr/core/WindowLevelLut` — 65536 项查找表。窗宽窗位拖拽的全部性能来自
  这里：W/L 变化只重算 64KB 表 + 一次查表扫描，与 W/L 数值无关。
  正片（反相）在映射后取 `255 - out`，**不修改原始像素**。
- `dr/core/Densitometer` — 电子黑度计，`D = log10(I0 / I)`。
  未标定时返回 `NaN`（黑度 0 是合法结果，不能拿 0 当哨兵）。
  区域统计在**黑度域**上做（直接对灰度求均值再取 log 是 Jensen 不等式错误）。
- `dr/core/PixelSpacing` — 像素间距。X/Y 各一个值，支持非等比。
  `isValid()`（数值合理）与 `isPhysicalValid()`（数值合理**且**已标定）
  分开 —— 默认构造的 1.0 mm/px 数值上合理但没标定，不能拿去算 mm。
- `dr/core/Geometry` — 纯函数换算：像素↔毫米长度、面积、圆面积、
  90° 步进旋转、水平/垂直镜像、标尺刻度密度（1/2/5×10ⁿ 阶梯）。

**ui 层**

- `dr/ui/Theme` — 深/浅两套 QPalette + QSS。颜色全部集中在 `Theme`，
  业务代码无颜色字面量。占位符用显式 `replace()` 填充（见下方「修复」）。
- `dr/ui/ImageCanvas` — `QGraphicsView` 画布。三层 Z 值（底图 0 / 标尺 10 /
  标注 20 / 十字光标 30）、纯黑背景、滚轮以鼠标为锚点缩放、
  左上角 `W/L/S` 叠加、mm 标尺。
- `dr/ui/FileTreePanel` + `FileEntryListModel` — 左侧文件面板。
  **不用 `QFileSystemModel`**（283 个 DICOM 目录下会卡），自建扁平模型，
  过滤大小写不敏感，`sourceIndexOf` 做过滤前后的下标换算。
  加载失败的文件标**红**而不是灰（深色主题下灰字几乎不可读）。
- `dr/ui/ThumbnailCache` — `QThreadPool` 异步缩略图。排队去重 +
  并发上限 8 + 过期丢弃；解码器由 io 层注入，ui 层不碰 GDCM。
- `dr/ui/PropertyPanel` — 右侧三页签（评片信息 / 图片工具 / 设置）。
  「标准」下拉可编辑且**会插入候选外的值**（企业内控标准不能被静默丢弃）。
- `dr/ui/ToolBarBuilder` — 46 个动作（27 视图 + 19 工具），一次装配。
  工具类进 `QActionGroup`（exclusive）。每个动作都有 ToolTip + StatusTip。
- `dr/io/Loader` — io 层加载契约（M1 桩，M3 落地）。
- `dr/app/ReviewWorkbench` — 三栏工作台容器。

**测试**

- `tests/tst_dr_core.cpp` — 28 个用例（LUT / 几何换算 / 黑度 / 影像统计）。
- `tests/tst_dr_gui.cpp` — 21 个用例（主题、工具栏、画布坐标、面板信号、
  文件模型）。这一层抓到了 core 层抓不到的失败：控件构造期崩溃、
  命名空间解析错误、动作漏建、快捷键作用域配错。

**集成**

- `MainWindow` 新增第 6 个页面「评片工作台」。与「人工复核」页**并存**
  而非替代：复查页是表格驱动（批量改数据），工作台是影像驱动（判读
  单个缺陷的位置与大小）。
- 状态栏中段新增常驻 `W/L/S` 读数（Prompt §3.5）。
- `CMakeLists.txt`：`weldgui` 加入 `src/dr/**` 源文件。
- `tests/CMakeLists.txt`：新增 `dr_core`、`dr_gui` 两个 ctest 目标。

### 修复（既有代码，非本次新增）

这些是**开发 DR 子系统时暴露出来的既有缺陷**，已一并修掉：

- **`--selftest` / 单元测试在离屏环境下必崩（SIGABRT）** ——
  `AppPaths::appDir()` 在 `QApplication` 构造**之前**调用
  `QCoreApplication::applicationDirPath()`，Qt 会用空的 app dir 初始化并
  缓存 `libraryPaths()`，导致之后按空路径找平台插件：
  `qt.qpa.plugin: Could not find the Qt platform plugin "offscreen" in ""`。
  改为：`QCoreApplication` 存在时用它，不存在时直接解析 `/proc/self/exe`
  （Linux）/ `_NSGetExecutablePath`（macOS）。
- **`build/qt.conf` 污染开发构建** ——
  `cmake/BundleRuntime.cmake` 把打包用的 `qt.conf` 生成到二进制根目录。
  Qt 会自动读取可执行文件同目录的 `qt.conf`，于是开发期直接跑
  `./build/weldinspector` 时插件搜索路径被指向 `../lib/qt6/plugins`
  （开发树上不存在）→ 同样 qFatal。改为生成到 `build/package/`。
- **`MainWindow` 的 `signals:` 段位置** ——
  把它插在 public 成员中间会让 moc 把后面的 `loadDetector` 当成信号，
  在 `mocs_compilation.cpp` 生成 stub，与真定义撞
  `multiple definition of weld::MainWindow::loadDetector`。移到 public 段之后。

### DR 子系统内部修复

- **W/L 默认窗位偏暗半级** ——
  `65535 / 2` 的整数除法得 32767，正确中点是 `(65535 + 1) / 2 = 32768`。
  与截图里的 `L:32768` 也对不上。
- **`adjustWidth` / `adjustLevel` 会原地踏步** ——
  `W=5, ×0.9 → round(4.5) = 5`，返回 false 且 W 再也不变。
  「连点增加对比度」看起来完全没反应，且永远走不到 W 的下限 1。
  现在保证每次调用都有 ±1 的进展。
- **坐标换算忽略滚动偏移** ——
  `viewToImage` / `imageToView` 原本用 `transform()`（只有缩放），
  图一滚起来读数就全错。而「显示全图 → 滚动 → 吸管读数」正是评片最常见的
  动作序列。改用 `viewportTransform()`。
- **缩放锚点补偿完全无效** ——
  原写法「缩放后量漂移，再 `setValue(value + drift)`」：Qt 在 `scale()` 之后
  自己就会按新变换重算滚动条位置，所以 drift 叠在一个被动过的基点上，
  实测漂移 112.5px 纹丝不动。改为闭式解
  `V_target = imageBefore * s_new - anchorView`，与 Qt 的内部调整无关。
- **坐标换算截断到整数像素** ——
  `mapToScene()` / `mapFromScene()` 只收整数 `QPoint`。
  高 DPI 屏上鼠标坐标是物理像素，误差放大后吸管读点明显偏。
  改用 `viewportTransform().map/inverted().map` 全浮点。
- **「显示全图」在小图上会撑爆画布** ——
  图标尺寸的图在 1600px 画布上适配得 zoom ≈ 25，超出 8.0 上限，
  且用户既滚不回去也放不大。`fitToView` / `fitToWidth` 现在钳位。
- **QSS 颜色静默串位** ——
  `QString::arg` 的多参数重载把 `%(name)s` 按**出现顺序**绑定到 `%1..%N`，
  加一个新占位符就会让颜色错位（选中态变成亮蓝，没人看得出是 bug）。
  改为显式 `replace()`，加错名字会留下未替换的 `%(xxx)s`，可被单测抓到。
- **`PixelSpacing(0.2, 0.2)` 被判为「未标定」** ——
  构造函数默认值是 `Source::kDefault`，于是调用方明确传了真实间距，
  `isPhysicalValid()` 仍返回 false，Geometry 一律拒绝换算。
  改为默认 `kManual`（给了数值就是一次标定）。
- **`ThumbnailCache` 析构后回调** ——
  `FileTreePanel` 的滚动防抖定时器原本是函数内的 `static` 局部变量挂 `qApp`，
  面板销毁后仍被唤醒并回调已析构的 `this`。改为挂 `this`。
- **`QActionGroup` 前置声明不足以使用** ——
  `ToolBarBuilder.h` 里只有指针，够用；但测试要调 `isExclusive()` /
  `actions()`，必须显式 `#include <QActionGroup>`。

### 已知限制（M1 范围内的有意取舍）

- `FileTreePanel::setDirectory()` **同步**扫描目录。283 项本地盘约十几毫秒，
  可接受；但网络盘上会是几百毫秒，M3 必须换成后台线程 + `QFutureWatcher`。
- `io/Loader` 是接口桩，M1 不解码任何影像。因此工作台选中文件只更新文件名。
- 图标用 `QStyle::standardIcon` 兜底（M1 不带 SVG 资源）。
- 旋转/镜像已接入 `ImageCanvas`（90° 步进 + 水平/垂直镜像），
  但**标注坐标的同步变换**尚未接线 —— `rebuildTransformedImage()` 只重排像素。
  标注系统 M5 落地时，必须让每个标注的点跟着走同样的映射，否则框会留在原地。
  `Geometry::rotateQuarter` / `mirrorHorizontal` / `mirrorVertical` 已就位。
- 无标注系统，`PropertyPanel` 的标注列表恒为空 —— M5。
- 无 `QUndoStack` —— M4。
- W/L 拖拽（鼠标直接改 W/L）尚未接入 —— M4 的窗宽窗位工具。
  M1 只有工具栏上的加减对比度/亮度按钮。