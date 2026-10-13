# 发布规范（RELEASING）

> **一个版本号，两端产物；tag 不带平台后缀。**
>
> 本文是 v1.3.0 起的统一口径。`v1.2.0-win64` 那种「Windows 单独起一条版本线」
> 的做法不再使用 —— 它会让同一个产品出现两个互相追不上的版本号。

---

## 一、版本号（SemVer）

`vMAJOR.MINOR.PATCH`，Linux 与 Windows **共用同一个号**。

| 位 | 何时 +1 | 例子 |
|---|---|---|
| MAJOR | 不兼容变更：数据库 schema 需迁移、CLI 参数或输出格式破坏性改动、模型接口变更 | `v2.0.0` |
| MINOR | 向后兼容的新功能 / **新平台** | `v1.3.0`（新增 Windows 支持） |
| PATCH | 向后兼容的修复：bug、打包、依赖升级 | `v1.3.1` |

- 预发布：`v1.4.0-rc.1`、`v1.4.0-beta.2` —— GitHub 上勾 **Pre-release**。
- ⚠️ **tag 里绝不带 `-win64` / `-linux` 后缀。** 平台只出现在**产物文件名**里。

---

## 二、Tag

- 形式：annotated tag，如 `v1.3.0`。
- **一个版本一个 tag**，指向两端共同构建的**同一个 commit**。
- 推送：`git push origin v1.3.0`。

```bash
git tag -a v1.3.0 -m "焊缝智能评片系统 1.3.0：Windows 支持 + 统一版本线"
git push origin v1.3.0
```

---

## 三、Release 标题

```
焊缝智能评片系统 v1.3.0
```

仅当某版**确实只发单一平台**时才标注平台，例如
`焊缝智能评片系统 v1.3.0（Hotfix · Windows）` —— 这是例外，应尽量避免。

---

## 四、产物命名

格式：`WeldInspector-<version>-<平台>[-<架构>].<扩展名>`

| 平台 | 文件 | 说明 |
|---|---|---|
| Windows x64 | `WeldInspector-1.3.0-win64.exe` | NSIS 安装包 |
| Windows x64 | `WeldInspector-1.3.0-win64.zip` | 免安装绿色包 |
| Linux x86_64 | `WeldInspector-1.3.0-linux-x86_64.tar.gz` | 免安装绿色包 |

名字由 CPack 的 `${PROJECT_VERSION}` 驱动（见 `cmake/Packaging.cmake`），
改对版本号，两端产物名自动一致。

---

## 五、发布流程

1. **改版本号**（以下都要改到，`.rc` 用 `@PROJECT_VERSION@` 自动跟随）：
   - `CMakeLists.txt` → `project(... VERSION x.y.z)`
   - `src/app/config.h` → `kAppVersion`（界面 / `--version` / 关于框都用它）
   - `LICENSES/description.txt`
   - `packaging/linux/安装说明.txt`（示例文件名）
2. **提交**：`release: 1.3.0（<要点>）`
3. **用该 commit 同时构建两端**：
   ```bash
   scripts/package-linux-docker.sh      # → build/linux-package-out/
   ```
   ```powershell
   scripts/build-windows.ps1 -OrtDir <ORT> -QtDir <Qt>
   #                                  → build/windows/dist/
   ```
   ⚠️ 两端必须来自**同一个 commit**，否则同一版本号下的两份产物内容不一致。
4. **打 tag**（见第二节）并推送。
5. **创建 Release**：标题见第三节，说明按
   [`.github/release-notes-template.md`](.github/release-notes-template.md) 填，
   附上两端**全部**产物。
6. **把验证结果写进说明**（见第六节）。

---

## 六、发布前检查

- ctest 全绿（当前 9/9）。
- Linux 包：`scripts/verify-linux-package.sh <tar.gz>` 通过（glibc 基线 + 解压自检）。
- Windows 包：干净 PATH 下 `weldinspector_console.exe --selftest` 退出码 0。
- 两端 `--version` 都报**同一个**版本号。

---

## 七、单平台延期怎么办

宁可将该版本设为 **draft / Pre-release**，或**推迟 tag**，
也**不要**为单个平台另起一个版本号。

原因：版本号是用户用来对齐「两端是不是同一版」的唯一锚点。一旦允许
`v1.3.0` 之外再出现 `v1.3.0-win64`，就会重新分裂成两条追不上的线 ——
这正是本文要消除的历史问题。
