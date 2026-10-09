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
# CMAKE_INSTALL_LIBDIR=lib：Ubuntu 在 /usr 前缀下默认用 lib/x86_64-linux-gnu，
# 绿色包里带多架构子目录很别扭，统一成 lib/。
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
# 冒烟验证：解压后跑自检。
# 启动脚本把 LD_LIBRARY_PATH 指向包内 lib/，所以这里用的是**随包运行库**，
# 能证明依赖收集没漏（少了哪个 .so 会在这一步直接报出来）。
# 注意：容器里仍装了 Qt/ORT，系统库（X11/GL 等）来自容器 —— 这是预期行为，
# 那些库由目标系统提供。
# ---------------------------------------------------------------------------
info "解压并自检"
VERIFY_DIR="$(mktemp -d)"
tar -xzf "${OUT}"/WeldInspector-*-linux-*.tar.gz -C "${VERIFY_DIR}"
PKG_ROOT="$(find "${VERIFY_DIR}" -mindepth 1 -maxdepth 1 -type d | head -n1)"
info "包根目录：${PKG_ROOT}"

if [[ ! -f "${PKG_ROOT}/启动焊缝智能评片系统.sh" ]]; then
    red "启动脚本缺失"
    exit 1
fi

# offscreen 平台插件随包，无显示环境也能跑。
QT_QPA_PLATFORM=offscreen "${PKG_ROOT}/启动焊缝智能评片系统.sh" --selftest || {
    red "自检失败 —— 检查依赖收集与 RPATH"
    find "${PKG_ROOT}" -name '*.so*' | head -50
    exit 1
}

# 确认随包字体与 schema 都能被找到（paths.cpp 的候选路径）。
test -f "${PKG_ROOT}/share/weldinspector/resources/schema.sql" || { red "缺 schema.sql"; exit 1; }
test -f "${PKG_ROOT}/share/weldinspector/assets/fonts/SourceHanSansSC-Regular.otf" || { red "缺随包字体"; exit 1; }

green "自检通过"
