#!/usr/bin/env bash
# 在 Dockerfile.package 的容器里执行：配置 → 编译 → 测试 → 出 tar.gz。
#
# 不要直接在宿主机跑（宿主机缺 Qt6 6.5+/ORT 路径，glibc 也未必对）。
# 入口是 scripts/package-linux-docker.sh。
#
# 参数：
#   $1 源码目录（容器内路径，默认 /src）
#   $2 产物输出目录（默认 /out）
#   $3 构建目录（默认 /build，建议放在挂载卷之外的容器内路径）
set -euo pipefail

SRC="${1:-/src}"
OUT="${2:-/out}"
BUILD="${3:-/build}"

: "${QT_DIR:?缺少 QT_DIR 环境变量（应指向 Qt 安装前缀，如 /opt/Qt/6.5.3/gcc_64）}"
: "${ORT_DIR:?缺少 ORT_DIR 环境变量（应指向 ONNX Runtime 解压目录）}"

red()   { printf '\033[31m%s\033[0m\n' "$*"; }
green() { printf '\033[32m%s\033[0m\n' "$*"; }
info()  { printf '\033[36m==>\033[0m %s\n' "$*"; }

info "Qt      : ${QT_DIR}"
"${QT_DIR}/bin/qmake" -query QT_VERSION
info "ONNX RT : ${ORT_DIR}"
info "源码    : ${SRC}"
info "构建    : ${BUILD}"
info "产物    : ${OUT}"

mkdir -p "${OUT}"

# ---------------------------------------------------------------------------
# 配置
# ---------------------------------------------------------------------------
# CMAKE_INSTALL_LIBDIR=lib：发行版在 /usr 前缀下默认用 lib/x86_64-linux-gnu
# 或 lib64，绿色包里带架构子目录很别扭，统一成 lib/。
info "配置"
cmake -S "${SRC}" -B "${BUILD}" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -DCMAKE_INSTALL_LIBDIR=lib \
    -DCMAKE_PREFIX_PATH="${QT_DIR};${ORT_DIR}" \
    -DORT_INCLUDE_DIR="${ORT_DIR}/include" \
    -DORT_LIBRARY="${ORT_DIR}/lib/libonnxruntime.so" \
    -DWELD_BUILD_TESTS=ON \
    -DWELD_WITH_CONSOLE=ON \
    -DWELD_PACKAGE=ON

# ---------------------------------------------------------------------------
# 编译
# ---------------------------------------------------------------------------
info "编译"
cmake --build "${BUILD}" -j"$(nproc)"

# ---------------------------------------------------------------------------
# 测试（打包前的闸门）
# ---------------------------------------------------------------------------
# 容器里没有显示器。测试用例本身在 tests/CMakeLists.txt 里设了
# QT_QPA_PLATFORM=offscreen，这里再显式导出一遍兜底（也覆盖将来新增的用例）。
export QT_QPA_PLATFORM=offscreen

info "单元测试"
ctest --test-dir "${BUILD}" --output-on-failure -R core

info "端到端冒烟（无模型时自动跳过推理段）"
ctest --test-dir "${BUILD}" --output-on-failure -R smoke

# ---------------------------------------------------------------------------
# 打包
# ---------------------------------------------------------------------------
info "打包（TGZ）"
# ⚠️ CPack 会把临时暂存目录 _CPack_Packages 建在 CPACK_PACKAGE_DIRECTORY（-B）下。
#    如果 -B 指向挂载进来的 /out，宿主工程目录里就会多出一堆 **root 属主**的文件，
#    普通用户删不掉。所以打包在容器内部完成，只把 tar.gz 拷到 OUT。
cpack --config "${BUILD}/CPackConfig.cmake" -B "${BUILD}/dist" -G TGZ
cp "${BUILD}"/dist/*.tar.gz "${OUT}/"

# 产物归属：容器里是 root，写出来的文件宿主用户可能删不掉。
# 宿主脚本通过 WELD_UID / WELD_GID 传当前用户；没传就跳过。
if [[ -n "${WELD_UID:-}" && -n "${WELD_GID:-}" ]]; then
    chown "${WELD_UID}:${WELD_GID}" "${OUT}"/*.tar.gz 2>/dev/null || true
fi

green "产物："
ls -lh "${OUT}"

# ---------------------------------------------------------------------------
# 基线闸门：核对随包**每个 ELF** 的 glibc / libstdc++ 需求。
#
# 为什么要有这一步：目标里最老的一档是 CentOS 8 / UOS 20 / Deepin 20
# （glibc 2.28 + libstdc++ GLIBCXX_3.4.25）。运行时自检只能验 glibc 一侧，
# 而 libstdc++ 一侧（比如发行版 libgdcm 用 GCC 9 编出来的 GLIBCXX_3.4.26）
# 只有离线扫符号才看得出。超线就在打包阶段直接失败，别等用户在现场踩。
# ---------------------------------------------------------------------------
info "基线核查（CentOS 8 / glibc 2.28）"
bash "${SRC}/scripts/check-glibc-baseline.sh" "${OUT}"/WeldInspector-*-linux-*.tar.gz

# ---------------------------------------------------------------------------
# 冒烟验证：解压后跑自检。
# 启动脚本把 LD_LIBRARY_PATH 指向包内 lib/，所以这里用的是**随包运行库**，
# 能证明依赖收集没漏（少了哪个 .so 会在这一步直接报出来）。
# 注意：容器里仍装了 Qt/ORT，系统库（X11/GL 等）来自容器 —— 这是预期行为，
# 那些库由目标系统提供。
# ---------------------------------------------------------------------------
info "解压并自检"
# ⚠️ 不用 find：构建镜像（Rocky 8 最小镜像）里没有 findutils。
VERIFY_DIR="$(mktemp -d)"
tar -xzf "${OUT}"/WeldInspector-*-linux-*.tar.gz -C "${VERIFY_DIR}"
PKG_ROOT=""
for _d in "${VERIFY_DIR}"/*/; do
    if [[ -d "${_d}" ]]; then PKG_ROOT="${_d%/}"; break; fi
done
info "包根目录：${PKG_ROOT}"

if [[ ! -f "${PKG_ROOT}/启动焊缝智能评片系统.sh" ]]; then
    red "启动脚本缺失"
    exit 1
fi

# ---------------------------------------------------------------------------
# patchelf 体积探针。
#
# patchelf 给每个随包 .so 写 RPATH；一旦换成有问题的版本，它会把每个 .so
# 撑大几十倍——实测 PyPI 的 patchelf 0.19.1 wheel 在 el8 上把 33 KB 的
# libuuid 写成 2.1 MB，整个 lib/ 全是 2 MB 的填充，而产物**表面上还能跑**。
# 体积是唯一明显的信号，就在这里卡一道（正常 libuuid 约 30 KB）。
# ---------------------------------------------------------------------------
UUID_LIB="$(ls "${PKG_ROOT}"/lib/libuuid.so.1.* 2>/dev/null | head -n1 || true)"
if [[ -n "${UUID_LIB}" ]]; then
    UUID_SIZE="$(stat -c %s "${UUID_LIB}")"
    if [[ "${UUID_SIZE}" -gt 300000 ]]; then
        red "libuuid 被撑到 ${UUID_SIZE} 字节（正常约 30 KB）—— patchelf 版本有问题"
        exit 1
    fi
    info "patchelf 体积探针：libuuid = ${UUID_SIZE} 字节 ✓"
fi

# offscreen 平台插件随包，无显示环境也能跑。
QT_QPA_PLATFORM=offscreen "${PKG_ROOT}/启动焊缝智能评片系统.sh" --selftest || {
    red "自检失败 —— 检查依赖收集与 RPATH"
    find "${PKG_ROOT}" -name '*.so*' 2>/dev/null | head -50 || ls -R "${PKG_ROOT}/lib" | head -60
    exit 1
}

# 确认随包字体与 schema 都能被找到（paths.cpp 的候选路径）。
test -f "${PKG_ROOT}/share/weldinspector/resources/schema.sql" || { red "缺 schema.sql"; exit 1; }
test -f "${PKG_ROOT}/share/weldinspector/assets/fonts/SourceHanSansSC-Regular.otf" || { red "缺随包字体"; exit 1; }

green "自检通过"
