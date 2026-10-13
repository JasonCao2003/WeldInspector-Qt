<!--
发布说明模板。复制到 GitHub Release 的说明框，或：
  gh release create v1.3.0 --notes-file .github/release-notes-template.md <产物...>

替换所有 <占位>：<version>、<概览>、<变更条目>。
规范见仓库根目录 RELEASING.md。
-->

## 概述

<一句话说明本版重点。>

## 变更

- feat: …
- fix: …
- build: …

## 下载

| 平台 | 文件 | 说明 |
|---|---|---|
| Windows (x64) | `WeldInspector-<version>-win64.exe` | NSIS 安装包 |
| Windows (x64) | `WeldInspector-<version>-win64.zip` | 免安装绿色包 |
| Linux (x86_64) | `WeldInspector-<version>-linux-x86_64.tar.gz` | 免安装绿色包 |

## 系统要求

- **Windows**：Windows 10 / 11 x64。
- **Linux**：glibc ≥ 2.28（CentOS / Rocky 8+、Ubuntu 20.04+、UOS 20 / Deepin 20），
  以及桌面依赖（X11 / Wayland、字体、D-Bus）。

## 验证

- ctest 9/9 通过。
- Linux 包：`scripts/verify-linux-package.sh` 通过（glibc 基线 + 解压自检）。
- Windows 包：干净 PATH 下 `--selftest` 退出码 0。

## 模型

模型权重**不随包分发**（约 393 MB）。用 `--install-model <URL|路径>` 安装，
或在「设置 → 模型管理」导入。
