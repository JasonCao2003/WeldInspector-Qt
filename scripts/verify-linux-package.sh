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
#   WELD_VERIFY_IMAGE  验证用镜像，默认 rockylinux:8（主目标 CentOS 8 同源）
#                      建议对每个目标系统各跑一遍：
#                        rockylinux:8            ← 主目标（CentOS 8 / UOS 20 / Deepin 20 同代）
#                        ubuntu:20.04 / ubuntu:22.04
#                        <UOS / Deepin / Kylin 的官方基础镜像>
#  脚本会按包管理器自动分支（apt / dnf / yum）。
set -euo pipefail

TGZ="${1:?用法: $0 <WeldInspector-*.tar.gz>}"
[[ -f "${TGZ}" ]] || { echo "找不到文件：${TGZ}" >&2; exit 1; }
TGZ="$(cd "$(dirname "${TGZ}")" && pwd)/$(basename "${TGZ}")"

IMAGE="${WELD_VERIFY_IMAGE:-rockylinux:8}"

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

# ⚠️ 只装「任何桌面系统都自带」的图形/系统库。
#    绝不能装 qt6-base / libonnxruntime / libgdcm —— 否则验证就没有意义了。
#    验证镜像可以是 Debian/Ubuntu 系（apt）或 RHEL/CentOS/UOS 系（dnf/yum），
#    所以这里按包管理器分支。
if command -v apt-get >/dev/null 2>&1; then
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -qq
    # ⚠️ 故意**不装** libxcb-cursor0 / libxcb-icccm4 / libxcb-image0 /
    #    libxcb-keysyms1 / libxcb-render-util0 —— 这几个由随包提供
    #    （CentOS 8 上根本没有 libxcb-cursor），留空才能让下面的
    #    「平台插件依赖自洽检查」真的证明绿色包自带它们。
    apt-get install -y -qq --no-install-recommends \
        libgl1 libglx-mesa0 libegl1 libopengl0 \
        libxkbcommon0 libxkbcommon-x11-0 \
        libxcb1 libxcb-randr0 libxcb-render0 libxcb-shape0 \
        libxcb-sync1 libxcb-xfixes0 libxcb-xkb1 libxcb-shm0 \
        libwayland-client0 libwayland-cursor0 libwayland-egl1 \
        libgssapi-krb5-2 \
        libdbus-1-3 libfontconfig1 libfreetype6 libexpat1 libglib2.0-0 \
        >/dev/null
elif command -v dnf >/dev/null 2>&1 || command -v yum >/dev/null 2>&1; then
    PM="$(command -v dnf || command -v yum)"
    # el8 把 libxcb 打成一个整包（不像 Debian 拆成 libxcb-*）。
    # libglvnd-opengl 提供 libOpenGL.so.0（Qt6Gui 直接依赖），桌面系统都有。
    # libwayland-* 同理：任何带 Wayland 会话的桌面都自带（纯 X11 系统没有也不影响，
    # 那时 Qt 根本不会去加载 wayland 平台插件）。
    "$PM" -y --setopt=install_weak_deps=False install \
        mesa-libGL mesa-libEGL mesa-libGLU libglvnd-opengl \
        libxkbcommon libxkbcommon-x11 libxcb libX11 \
        libwayland-client libwayland-cursor libwayland-egl \
        dbus-libs fontconfig freetype expat glib2 \
        >/dev/null
    # ⚠️ 故意**不装** xcb-util-*：el8 里根本没有 xcb-util-cursor
    #    （RHEL 9 才加），这几个必须由随包提供 —— 留空正好让下面的
    #    「平台插件依赖自洽检查」去证明绿色包自带它们。
else
    red "无法识别的发行版：既没有 apt-get 也没有 dnf/yum"
    exit 1
fi

echo "--- 验证环境 ---"
. /etc/os-release && echo "发行版：${PRETTY_NAME}"
# ⚠️ 末尾的 || true 不能省：脚本开了 pipefail，而 head 读够 1 行就退出，
#    ldd 若还在写就会吃到 SIGPIPE → 整条管道返回 141 → set -e 直接中断。
ldd --version 2>&1 | head -n1 || true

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
root=""
for d in /t/*/; do if [ -d "$d" ]; then root="${d%/}"; break; fi; done
echo "包根目录：${root}"

echo "--- 包内依赖自洽检查（ldd 必须全部解析到包内或系统）---"
if ldd "${root}/bin/weldinspector" | grep -q "not found"; then
    red "❌ 存在未解析的动态库："
    ldd "${root}/bin/weldinspector" | grep "not found"
    exit 1
fi
echo "OK：无未解析依赖"

# 平台插件是 dlopen 进来的，不在可执行文件的 ldd 里 —— 单独核一遍。
echo "--- 平台插件依赖自洽检查（xcb / wayland）---"
pluginFailed=0
for so in "${root}"/lib/qt6/plugins/platforms/*.so; do
    if ldd "${so}" 2>/dev/null | grep -q "not found"; then
        red "❌ $(basename "${so}") 存在未解析的动态库："
        ldd "${so}" | grep "not found"
        pluginFailed=1
    fi
done
[ "${pluginFailed}" -eq 0 ] || exit 1
echo "OK：全部平台插件依赖可解析（含随包的 libxcb-cursor）"

echo "--- 自检 ---"
QT_QPA_PLATFORM=offscreen "${root}/启动焊缝智能评片系统.sh" --selftest

green "✅ 绿色包在 ${PRETTY_NAME} 上解压即用"
'
