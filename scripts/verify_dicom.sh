#!/usr/bin/env bash
# 验收闸门：GDCM / DICOM 链路的完整验证。
#
# 打包到 UOS / 麒麟 / Ubuntu / RHEL 之前**必须**跑一遍这个脚本（阶段 5）。
# 它验证的是「换了平台之后最容易悄悄坏掉」的那几件事：
#
#   1. GDCM 真的被找到并链接进二进制（不是静默回退）
#   2. 自检九项全绿 ——「压缩 DICOM 解码」必须是 ✓
#   3. 单测全绿，且**没有 QSKIP**（跳过 = 那一项其实没测到）
#   4. 真实 .dcm 能端到端解码 + 推理
#   5. 数值对拍通过（装了 GDCM 后这是**必须**的 —— MEMORY §4.3 的硬要求：
#      解码路径变了，预处理张量也会跟着变）
#
# 用法：
#   scripts/verify_dicom.sh                     # 1~4
#   scripts/verify_dicom.sh --gold <dir>        # 1~5（含数值对拍）
#
# ⚠️ 退出码 0 = 全部通过。任何一项失败都会返回非 0。

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="${ROOT}/build"
GOLD=""
MODEL="${WELD_MODEL:-${HOME}/.local/share/WeldInspector/models/weld_detector.onnx}"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --gold) GOLD="$2"; shift 2 ;;
        --model) MODEL="$2"; shift 2 ;;
        *) echo "用法: $0 [--gold <dir>] [--model <onnx>]" >&2; exit 2 ;;
    esac
done

# ⚠️ 把相对路径解析成绝对路径 —— 脚本内部不 cd，相对路径会按调用者的 cwd
#    解析，而 weldinspector 按自己的 cwd 找文件，两边对不上就成了「文件不存在」。
abspath() {
    local p="$1"
    [[ -e "${p}" ]] || { printf '%s' "${p}"; return; }
    printf '%s' "$(cd "$(dirname "${p}")" && pwd)/$(basename "${p}")"
}
[[ -n "${MODEL}" ]] && MODEL="$(abspath "${MODEL}")"
[[ -n "${GOLD}" ]] && GOLD="$(abspath "${GOLD}")"

FAILED=0
step() { printf '\n\033[36m==> %s\033[0m\n' "$*"; }
ok()   { printf '\033[32m  ✓ %s\033[0m\n' "$*"; }
bad()  { printf '\033[31m  ✗ %s\033[0m\n' "$*"; FAILED=1; }

if [[ ! -x "${BUILD}/weldinspector" ]]; then
    bad "找不到 ${BUILD}/weldinspector —— 先跑 scripts/build.sh"
    exit 1
fi

# ---------------------------------------------------------------------------
step "1/5 GDCM 是否真的编进二进制"
# ---------------------------------------------------------------------------
# 关键点：GDCM 可能「库找到了但没链接」或「头文件没找到」，两者都会静默回退成
# 「不支持 .dcm」。这里直接查**实际的编译命令**，比看运行时输出更早发现问题。
#
# ⚠️ 不要去 CMakeCache.txt 里找 WELD_HAVE_GDCM —— 它是普通变量不是 cache
#    变量（只有 option()/set(... CACHE) 才会进 cache），在那里找永远找不到，
#    会误报成「未启用 GDCM」。真正的判据在 flags.make / build.ninja 里。
find_gdcm_flag() {
    local flags="${BUILD}/CMakeFiles/weldcore.dir/flags.make"
    if [[ -f "${flags}" ]] && grep -qE 'WELD_HAVE_GDCM=[1-9]' "${flags}"; then
        echo 1; return
    fi
    # Ninja 生成器
    if [[ -f "${BUILD}/build.ninja" ]] && grep -qE 'WELD_HAVE_GDCM=[1-9]' "${BUILD}/build.ninja"; then
        echo 1; return
    fi
    echo 0
}
GDCM_STATUS="$(find_gdcm_flag)"

if [[ "${GDCM_STATUS}" == "1" ]]; then
    ok "WELD_HAVE_GDCM=1"
else
    bad "WELD_HAVE_GDCM=0 —— .dcm 完全解不了。"
    echo "     目标平台装 GDCM 后**必须重新 cmake**（不是只 make）：" >&2
    echo "     sudo pacman -S gdcm   # Arch" >&2
    echo "     sudo apt install libgdcm-dev   # Debian/UOS/麒麟/Ubuntu" >&2
    echo "     sudo yum install gdcm   # RHEL 系" >&2
    echo "     头文件目录找不到时手工指定（版本号目录名各发行版不同）：" >&2
    echo "     cmake -S . -B build -DWELD_GDCM_INCLUDE_DIR=/usr/include/gdcm-3.2" >&2
fi

# GDCM 3.x 拆成了多个共享库，少链一个就会在链接期报 undefined reference。
#
# ⚠️ 不要去 weldcore.dir/link.txt 里数 —— weldcore 是**静态库**，没有
#    link.txt（那是可执行文件才有的）。而且 `grep` 在管道里返回非零会被
#    `set -o pipefail` + `set -e` 直接把脚本干掉（这就是它静默退出的原因）。
#    这里用 `|| true` 兜住，并且只统计最终可执行文件真正链进去的库。
if [[ "${GDCM_STATUS}" == "1" ]]; then
    LINKED=""
    for link_txt in "${BUILD}/CMakeFiles/weldinspector.dir/link.txt" \
                    "${BUILD}/CMakeFiles/weldinspector_console.dir/link.txt"; do
        [[ -f "${link_txt}" ]] || continue
        found="$(grep -o 'libgdcm[A-Za-z]*\.so' "${link_txt}" 2>/dev/null | sort -u | tr '\n' ' ' || true)"
        [[ -n "${found}" ]] && LINKED="${found}"
    done
    if [[ -n "${LINKED}" ]]; then
        ok "链接的 GDCM 库：${LINKED}"
    else
        echo "     （没找到可执行文件的 link.txt，跳过库数量统计）"
    fi
fi

# ---------------------------------------------------------------------------
step "2/5 环境自检（九项全绿）"
# ---------------------------------------------------------------------------
SELFTEST_JSON="$(mktemp -t weld-selftest-XXXXXX.json)"
trap 'rm -f "${SELFTEST_JSON}"' EXIT
# 注意：**不要**解析 stdout —— Windows GUI 子系统版没有 stdout。
if QT_QPA_PLATFORM=offscreen "${BUILD}/weldinspector" --selftest --selftest-json "${SELFTEST_JSON}"; then
    ok "自检退出码 0"
else
    bad "自检返回非 0（有致命项未通过）"
fi

# 用 JSON 确认「压缩 DICOM 解码」真的是 ✓，而不只是「没有致命项」
if command -v python3 >/dev/null 2>&1; then
    python3 - "${SELFTEST_JSON}" <<'PY'
import json, sys
report = json.load(open(sys.argv[1], encoding='utf-8'))
for check in report.get('checks', []):
    mark = 'OK ' if check['ok'] else ('FATAL' if check['fatal'] else 'warn')
    print(f"  [{mark}] {check['name']}: {check['detail']}")
dicom = [c for c in report.get('checks', []) if 'DICOM' in c['name']]
missing = [c for c in dicom if not c['ok']]
if missing:
    print("  \033[31m  ✗ DICOM 相关项未通过 —— .dcm 不能用\033[0m", file=sys.stderr)
    sys.exit(1)
sys.exit(0)
PY
    if [[ $? -eq 0 ]]; then
        ok "DICOM 相关自检项全部通过"
    else
        bad "DICOM 自检项未通过"
        FAILED=1
    fi
else
    echo "     （没有 python3，跳过 JSON 校验；请人工确认上方 DICOM 两项是 ✓）"
fi

# ---------------------------------------------------------------------------
step "3/5 单元测试（且不能有 QSKIP）"
# ---------------------------------------------------------------------------
# ⚠️ 必须检查 skipped 数：装了 GDCM 却因为宏没传下去而 QSKIP，
#    ctest 依然显示 Passed —— 那是假绿。
CORE_OUT="$(mktemp -t weld-core-XXXXXX.txt)"
QT_QPA_PLATFORM=offscreen "${BUILD}/tests/tst_core" > "${CORE_OUT}" 2>&1 || true
tail -2 "${CORE_OUT}" | sed 's/^/     /'
if grep -q "0 failed" "${CORE_OUT}" && ! grep -qE "[1-9][0-9]* skipped" "${CORE_OUT}"; then
    ok "core 单测全绿且无跳过"
else
    bad "core 单测有失败或跳过（跳过 = 那一项其实没测到）"
    FAILED=1
fi
rm -f "${CORE_OUT}"

SMOKE_OUT="$(mktemp -t weld-smoke-XXXXXX.txt)"
QT_QPA_PLATFORM=offscreen "${BUILD}/tests/tst_smoke" > "${SMOKE_OUT}" 2>&1 || true
tail -2 "${SMOKE_OUT}" | sed 's/^/     /'
if grep -q "0 failed" "${SMOKE_OUT}"; then
    ok "smoke 冒烟测试通过"
else
    bad "smoke 冒烟测试失败"
    FAILED=1
fi
rm -f "${SMOKE_OUT}"

# ---------------------------------------------------------------------------
step "4/5 真实 .dcm 端到端（解码 + 推理）"
# ---------------------------------------------------------------------------
# 用真实样本而不是探针片：真实片子才有 VOI / Rescale / 多帧这些分支。
DCM_SAMPLES="$(find "${ROOT}/../WeldInspector_pyqt/data/images" -iname '*.dcm' 2>/dev/null | head -5)"
if [[ -z "${DCM_SAMPLES}" ]]; then
    echo "     （没找到真实 .dcm 样本，跳过；仅前 3 项有意义）"
else
    if [[ ! -f "${MODEL}" ]]; then
        echo "     （没有模型 ${MODEL}，跳过推理段；只验解码）"
        MODEL=""
    fi
    while IFS= read -r sample; do
        [[ -z "${sample}" ]] && continue
        out="$(mktemp -t weld-dcm-XXXXXX.txt)"
        args=(--detect "${sample}" --output "${out}")
        [[ -n "${MODEL}" ]] && args+=(--model "${MODEL}")
        if QT_QPA_PLATFORM=offscreen "${BUILD}/weldinspector" "${args[@]}" 2>/dev/null \
           && grep -q "^尺寸：" "${out}"; then
            size="$(grep "^尺寸：" "${out}" | head -1)"
            ok "$(basename "${sample}")  ${size}"
        else
            bad "$(basename "${sample}") 解码/推理失败"
            FAILED=1
        fi
        rm -f "${out}"
    done <<< "${DCM_SAMPLES}"
fi

# ---------------------------------------------------------------------------
step "5/5 数值对拍"
# ---------------------------------------------------------------------------
if [[ -z "${GOLD}" ]]; then
    echo "     未提供 --gold，跳过。"
    echo "     ⚠️ 装了 GDCM 之后这一项是**必须**的：解码路径变了，预处理张量也会变。"
    echo "     生成黄金样本："
    echo "       /tmp/opencode/weldvenv/bin/python scripts/dump_golden.py \\"
    echo "           ../WeldInspector_pyqt/data/images --recursive -o gold/ \\"
    echo "           --model ../WeldInspector_pyqt/models/weld_detector.onnx --conf 0.25"
    echo "     然后：scripts/verify_dicom.sh --gold gold/"
elif [[ ! -d "${GOLD}" ]]; then
    bad "黄金样本目录不存在：${GOLD}"
    FAILED=1
elif [[ ! -x "${BUILD}/tests/weld_parity" ]]; then
    bad "找不到 ${BUILD}/tests/weld_parity"
    FAILED=1
else
    PARITY_ARGS=(--gold "${GOLD}")
    [[ -f "${MODEL}" ]] && PARITY_ARGS+=(--model "${MODEL}")
    if QT_QPA_PLATFORM=offscreen "${BUILD}/tests/weld_parity" "${PARITY_ARGS[@]}" 2>/dev/null; then
        ok "数值对拍通过（退出码 0）"
    else
        bad "数值对拍失败 —— 退出码非 0"
        FAILED=1
    fi
fi

# ---------------------------------------------------------------------------
printf '\n'
if [[ "${FAILED}" -eq 0 ]]; then
    printf '\033[32m验收通过：GDCM / DICOM 链路就绪，可以进入打包。\033[0m\n'
    exit 0
fi
printf '\033[31m验收未通过：上面标 ✗ 的项必须先解决，不要放行打包。\033[0m\n'
exit 1