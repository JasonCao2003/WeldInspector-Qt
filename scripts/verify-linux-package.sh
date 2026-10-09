#!/usr/bin/env bash
# 在「干净的」目标系统容器里验证 Linux 绿色包能不能跑。
#
# 与 package-linux-in-docker.sh 末尾那段自检的区别：
#   * 那段跑在**构建镜像**里（装着 Qt / ORT / GDCM），只能证明包内库优先；
#   * 这里跑在全新的目标发行版里，**只装任何桌面系统都有的图形/系统库**，
#     不装 Qt / ONNX Runtime / GDCM —— 这才真正证明「解压即用」。
#
# 用法：
#   scripts/verify-linux-package.sh build/linux-package-out/WeldInspector-*.tar.gz
#
# 环境变量：
#   WELD_VERIFY_IMAGE  验证用镜像，默认 ubuntu:22.04
#                      （换成 ubuntu:20.04 / kylin / uos 基础镜像即可验证对应系统）
set -euo pipefail

TGZ="${1:?用法: $0 <WeldInspector-*.tar.gz>}"
[[ -f "${TGZ}" ]] || { echo "找不到文件：${TGZ}" >&2; exit 1; }
TGZ="$(cd "$(dirname "${TGZ}")" && pwd)/$(basename "${TGZ}")"

IMAGE="${WELD_VERIFY_IMAGE:-ubuntu:22.04}"

red()   { printf '\033[31m%s\033[0m\n' "$*"; }
green() { printf '\033[32m%s\033[0m\n' "$*"; }
info()  { printf '\033[36m==>\033[0m %s\n' "$*"; }

command -v docker >/dev/null 2>&1 || { red "未找到 docker"; exit 1; }

info "验证镜像：${IMAGE}"
info "待验包  ：${TGZ}"

docker run --rm -v "${TGZ}:/pkg.tar.gz:ro" "${IMAGE}" bash -c '
set -euo pipefail
red()   { printf "\033[31m%s\033[0m\n" "$*"; }
green() { printf "\033[32m%s\033[0m\n" "$*"; }

export DEBIAN_FRONTEND=noninteractive
# ⚠️ 只装「任何桌面 Ubuntu 都自带」的图形/系统库。
#    绝不能装 qt6-base / libonnxruntime / libgdcm —— 否则验证就没有意义了。
apt-get update -qq
apt-get install -y -qq --no-install-recommends \
    libgl1 libglx-mesa0 libegl1 libopengl0 \
    libxkbcommon0 libxkbcommon-x11-0 \
    libxcb1 libxcb-cursor0 libxcb-icccm4 libxcb-image0 libxcb-keysyms1 \
    libxcb-randr0 libxcb-render-util0 libxcb-shape0 libxcb-xfixes0 \
    libxcb-xinerama0 libxcb-xkb1 libxcb-sync1 libxcb-render0 libxcb-shm0 \
    libdbus-1-3 libfontconfig1 libfreetype6 libexpat1 libglib2.0-0 \
    >/dev/null

echo "--- 验证环境 ---"
. /etc/os-release && echo "发行版：${PRETTY_NAME}"
ldd --version | head -n1

# 断言容器里确实没有随包提供的那些组件，否则验证不算数。
for lib in libQt6Core libonnxruntime libgdcmMSFF; do
    if ldconfig -p | grep -q "${lib}"; then
        red "❌ 验证环境里已有 ${lib} —— 请换成干净镜像"
        exit 1
    fi
done
echo "确认：系统未预装 Qt / ONNX Runtime / GDCM"

mkdir -p /t
tar -xzf /pkg.tar.gz -C /t
root=$(find /t -mindepth 1 -maxdepth 1 -type d | head -n1)
echo "包根目录：${root}"

echo "--- 包内依赖自洽检查（ldd 必须全部解析到包内或系统）---"
if ldd "${root}/bin/weldinspector" | grep -q "not found"; then
    red "❌ 存在未解析的动态库："
    ldd "${root}/bin/weldinspector" | grep "not found"
    exit 1
fi
echo "OK：无未解析依赖"

echo "--- 自检 ---"
QT_QPA_PLATFORM=offscreen "${root}/启动焊缝智能评片系统.sh" --selftest

green "✅ 绿色包在 ${PRETTY_NAME} 上解压即用"
'
