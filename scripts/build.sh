#!/usr/bin/env bash
# 构建 + 测试 + 打包的一键脚本。
#
# 用法：
#   scripts/build.sh              # 配置 + 编译
#   scripts/build.sh test         # 再跑单元测试与冒烟
#   scripts/build.sh verify       # DICOM / GDCM 验收闸门（打包前必跑）
#   scripts/build.sh verify gold/ models/weld_detector.onnx   # 含数值对拍
#   scripts/build.sh package      # 本机出 CPack 包（不含运行库，仅自测用）
#   scripts/build.sh docker       # 出 Linux 自包含绿色 tar.gz（容器内构建，推荐）
#   scripts/build.sh clean        # 从零重来
#
# 依赖缺失时 CMake 会打印 pacman/apt 命令并退出 —— 这里额外做一次前置检查，
# 免得看到一堆 C++ 错误才发现是缺库。

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="${ROOT}/build"
BUILD_TYPE="${BUILD_TYPE:-Release}"

# 本地预编译依赖的搜索路径（onnxruntime 解压到这下面即可，无需 sudo 安装）。
LOCAL_DEPS="${LOCAL_DEPS:-${ROOT}/third_party}"

red()   { printf '\033[31m%s\033[0m\n' "$*"; }
green() { printf '\033[32m%s\033[0m\n' "$*"; }
info()  { printf '\033[36m==>\033[0m %s\n' "$*"; }

check_deps() {
    local missing=0
    for header in "onnxruntime_cxx_api.h:onnxruntime-cpp"; do
        local file="${header%%:*}" pkg="${header##*:}"
        if ! find /usr/include /usr/local/include "${LOCAL_DEPS}" \
                  -name "$file" -print -quit 2>/dev/null | grep -q .; then
            red "缺少 ${pkg}（找不到 ${file}）"
            missing=1
        fi
    done
    if ! pkg-config --exists Qt6Widgets 2>/dev/null && [[ ! -d /usr/lib/qt6 ]]; then
        red "缺少 Qt6 Widgets"
        missing=1
    fi
    if [[ $missing -eq 1 ]]; then
        red ""
        red "安装依赖："
        red "  Arch:    sudo pacman -S qt6-base onnxruntime-cpu gdcm sqlite nlohmann-json libtiff"
        red "  Debian:  sudo apt install qt6-base-dev libonnxruntime-dev libgdcm-dev \\"
        red "                   libsqlite3-dev nlohmann-json3-dev libtiff-dev"
        red ""
        red "或把预编译包解压到 ${LOCAL_DEPS}，本脚本会自动找到。"
        exit 1
    fi
}

configure() {
    info "配置（${BUILD_TYPE}）"
    local args=(-S "${ROOT}" -B "${BUILD}" -DCMAKE_BUILD_TYPE="${BUILD_TYPE}")
    [[ -d "${LOCAL_DEPS}" ]] && args+=(-DCMAKE_PREFIX_PATH="${LOCAL_DEPS}")
    cmake "${args[@]}"
}

case "${1:-build}" in
    clean)
        info "清理"
        rm -rf "${BUILD}"
        ;;
    build)
        check_deps
        configure
        info "编译"
        cmake --build "${BUILD}" -j"$(nproc)"
        green "构建完成：${BUILD}"
        ;;
    test)
        check_deps
        configure
        cmake --build "${BUILD}" -j"$(nproc)"
        info "单元测试"
        ctest --test-dir "${BUILD}" --output-on-failure -R core
        info "端到端冒烟（无模型时自动跳过推理段）"
        QT_QPA_PLATFORM=offscreen ctest --test-dir "${BUILD}" --output-on-failure -R smoke
        green "测试通过"
        ;;
    verify)
        # DICOM / GDCM 验收闸门：打包到 UOS / 麒麟 / Ubuntu / RHEL 之前必跑。
        # 带黄金样本目录时会连数值对拍一起做（装了 GDCM 后这是必须的 ——
        # 解码路径变了，预处理张量也会跟着变）。
        #   scripts/build.sh verify
        #   scripts/build.sh verify --gold gold/ --model models/weld_detector.onnx
        #
        # ⚠️ 必须先 shift 掉动作名本身，否则 "verify" 会被当成
        #    verify_dicom.sh 的第一个参数（它只认 --gold / --model）。
        shift
        check_deps
        configure
        cmake --build "${BUILD}" -j"$(nproc)"
        "${ROOT}/scripts/verify_dicom.sh" ${1+"$@"}
        ;;
    parity)
        # 数值对拍：需要 Python 侧先导出黄金样本，故单独成一个动作。
        # 用法：
        #   python scripts/dump_golden.py data/images --recursive -o gold/ --model models/xx.onnx
        #   scripts/build.sh parity gold/ models/xx.onnx
        GOLD="${2:-gold}"
        MODEL="${3:-}"
        configure
        cmake --build "${BUILD}" -j"$(nproc)"
        info "数值对拍（黄金样本：${GOLD}）"
        local args=(--gold "${GOLD}")
        [[ -n "${MODEL}" ]] && args+=(--model "${MODEL}")
        "${BUILD}/weld_parity" "${args[@]}"
        ;;
    package)
        # 本机打包：产物**不含** Qt/GDCM/ONNX Runtime 等运行库，
        # 只能在装了依赖的机器上跑，仅用于验证 CPack 规则。
        # 要出能分发的 Linux 绿色包，用 `scripts/build.sh docker`。
        configure
        cmake --build "${BUILD}" -j"$(nproc)"
        info "打包"
        cpack --config "${BUILD}/CPackConfig.cmake" -B "${BUILD}/dist"
        green "产物在 ${BUILD}/dist"
        ;;
    docker|package-linux)
        # Linux 自包含绿色包：在 Rocky 8（glibc 2.28，= CentOS 8 同源）容器里
        # 构建 —— 基座与最老的目标系统对齐，并把 Qt / ONNX Runtime / GDCM /
        # libtiff 全部收进包内。两道门槛（glibc + libstdc++）由
        # scripts/check-glibc-baseline.sh 在打包末尾核查。
        exec "${ROOT}/scripts/package-linux-docker.sh"
        ;;
    *)
        red "用法：$0 [build|test|verify|parity|package|docker|clean]"
        red "  verify  [--gold <dir>] [--model <onnx>]   DICOM/GDCM 验收闸门"
        red "  docker                                    Linux 自包含绿色包（推荐）"
        exit 2
        ;;
esac