#!/usr/bin/env bash
# 一键出 Linux 自包含绿色包（在 Ubuntu 20.04 容器里构建，保证 glibc 基线）。
#
# 用法：
#   scripts/package-linux-docker.sh
#
# 需要本机装好 docker，且当前用户能跑 docker（否则加 sudo）。
# 首次运行会拉镜像并装 Qt/ORT，比较慢；之后走缓存。
#
# 产物：build/linux-package-out/WeldInspector-<版本>-linux-<架构>.tar.gz
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IMAGE="${WELD_IMAGE:-weldinspector-pkg:latest}"
OUT="${ROOT}/build/linux-package-out"

red()   { printf '\033[31m%s\033[0m\n' "$*"; }
green() { printf '\033[32m%s\033[0m\n' "$*"; }
info()  { printf '\033[36m==>\033[0m %s\n' "$*"; }

if ! command -v docker >/dev/null 2>&1; then
    red "未找到 docker。请安装 docker 后重试。"
    exit 1
fi

mkdir -p "${OUT}"

info "构建镜像 ${IMAGE}"
docker build -f "${ROOT}/Dockerfile.package" -t "${IMAGE}" "${ROOT}"

info "在容器里编译打包"
# 构建目录放容器内部的 /build，避免在源码树里留下一堆 root 属主的文件。
docker run --rm \
    -v "${ROOT}:/src:ro" \
    -v "${OUT}:/out" \
    -e WELD_UID="$(id -u)" \
    -e WELD_GID="$(id -g)" \
    "${IMAGE}" /src /out /build

green "产物在 ${OUT}"
ls -lh "${OUT}"
