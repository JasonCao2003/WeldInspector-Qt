#!/usr/bin/env bash
# 离线核查绿色包的「运行时下限」——防止基线悄悄回退。
#
# 为什么需要这个：
#   老的 Linux 目标系统（CentOS 8 / UOS 20 / Deepin 20）有两道**互相独立**的门槛，
#   运行时自检（--selftest）只能验其中一道：
#     1. glibc        —— 目标 glibc 太老 → "GLIBC_2.xx not found"
#     2. libstdc++    —— 目标 libstdc++ 太老 → "GLIBCXX_3.4.xx not found"
#                        （CXXABI_ 同理）
#   第二道尤其阴：Qt 6.5 官方二进制要 CXXABI_1.3.11，而发行版 libgdcm 若是用
#   GCC 9+ 编的，会把产物顶到 GLIBCXX_3.4.26 —— CentOS 8 的 libstdc++ 只到
#   3.4.25，于是「glibc 明明达标却起不来」。
#
#   所以打包时必须拿产物里的**每一个 ELF**去核这两个版本：
#   任何一处超过目标系统的上限，就在打包阶段直接失败，而不是等用户在现场踩。
#
# 用法：
#   scripts/check-glibc-baseline.sh build/linux-package-out/WeldInspector-*.tar.gz
#   scripts/check-glibc-baseline.sh /解压后的/包根目录
#
# 环境变量（默认值对应「CentOS 8 / glibc 2.28」目标）：
#   WELD_GLIBC_LIMIT   默认 2.28
#   WELD_GLIBCXX_LIMIT 默认 3.4.25   （CentOS 8 / Debian 10 的 libstdc++ 上限）
#   WELD_CXXABI_LIMIT  默认 1.3.11   （CentOS 8 / Debian 10 的 libstdc++ 上限）
#   WELD_GCC_LIMIT     默认 7.0.0    （各家 libgcc_s 都远高于产物的 GCC_4.0.0）
set -euo pipefail

TARGET="${1:?用法: $0 <WeldInspector-*.tar.gz | 包根目录>}"

GLIBC_LIMIT="${WELD_GLIBC_LIMIT:-2.28}"
GLIBCXX_LIMIT="${WELD_GLIBCXX_LIMIT:-3.4.25}"
CXXABI_LIMIT="${WELD_CXXABI_LIMIT:-1.3.11}"
GCC_LIMIT="${WELD_GCC_LIMIT:-7.0.0}"

red()   { printf '\033[31m%s\033[0m\n' "$*"; }
green() { printf '\033[32m%s\033[0m\n' "$*"; }
info()  { printf '\033[36m==>\033[0m %s\n' "$*"; }

command -v objdump >/dev/null 2>&1 || {
    red "未找到 objdump（binutils）。CentOS/Rocky: dnf install binutils；Debian/Ubuntu: apt install binutils"
    exit 1
}

CLEANUP=""
if [[ -f "${TARGET}" ]]; then
    TMP="$(mktemp -d)"
    CLEANUP="${TMP}"
    tar -xzf "${TARGET}" -C "${TMP}"
    # ⚠️ 不用 find：Rocky 8 的最小镜像里没有 findutils，而这个脚本要在
    #    构建容器里跑。纯 glob 就够（压缩包只有一个顶层目录）。
    ROOT=""
    for _d in "${TMP}"/*/; do
        if [[ -d "${_d}" ]]; then ROOT="${_d%/}"; break; fi
    done
else
    ROOT="${TARGET}"
fi
[[ -d "${ROOT}" ]] || { red "找不到包根目录：${ROOT}"; exit 1; }

[[ -z "${CLEANUP}" ]] || trap 'rm -rf "${CLEANUP}"' EXIT

info "包根目录：${ROOT}"
info "上限：GLIBC ≤ ${GLIBC_LIMIT} | GLIBCXX ≤ ${GLIBCXX_LIMIT} | CXXABI ≤ ${CXXABI_LIMIT} | GCC ≤ ${GCC_LIMIT}"

# actual > limit ？
is_over() {
    [[ "$(printf '%s\n%s\n' "$2" "$1" | sort -V | tail -n1)" == "$1" ]] && [[ "$1" != "$2" ]]
}

max_of() {  # $1=文件 $2=前缀（GLIBC / GLIBCXX / CXXABI / GCC）
    # ⚠️ 脚本开了 pipefail：grep 无匹配会返回 1，把整条管道判成失败 →
    #    再被 set -e 捕获。末尾 || true 把「没有该前缀」收敛成正常情况。
    objdump -T "$1" 2>/dev/null \
        | grep -oE "${2}_[0-9]+(\.[0-9]+)+" \
        | sed "s/^${2}_//" | sort -uV | tail -n1 \
        || true
}

# 收集全部 ELF：可执行文件 + 随包共享库 + Qt 插件（含 plugins/*/*）。
# 同样不用 find —— 见上面的说明。
shopt -s globstar nullglob
FILES=()
if [[ -f "${ROOT}/bin/weldinspector" ]]; then FILES+=("${ROOT}/bin/weldinspector"); fi
if [[ -f "${ROOT}/bin/weldinspector_console" ]]; then FILES+=("${ROOT}/bin/weldinspector_console"); fi
for _f in "${ROOT}"/lib/**/*.so*; do FILES+=("${_f}"); done
shopt -u globstar nullglob
[[ ${#FILES[@]} -gt 0 ]] || { red "包里没有任何 ELF，路径不对？"; exit 1; }

FAIL=0
WORST_GLIBC=""; WORST_GLIBCXX=""; WORST_CXXABI=""; WORST_GCC=""
BAD=()

for f in "${FILES[@]}"; do
    # 只处理 ELF：非 ELF 的 objdump 会直接没输出。
    g=$(max_of "$f" GLIBC);   gx=$(max_of "$f" GLIBCXX)
    ca=$(max_of "$f" CXXABI); gc=$(max_of "$f" GCC)
    rel="${f#"${ROOT}"/}"

    if [[ -n "${g}" ]]; then
        if [[ -z "${WORST_GLIBC}" ]] || is_over "${g}" "${WORST_GLIBC}"; then WORST_GLIBC="${g}"; fi
    fi
    if [[ -n "${gx}" ]]; then
        if [[ -z "${WORST_GLIBCXX}" ]] || is_over "${gx}" "${WORST_GLIBCXX}"; then WORST_GLIBCXX="${gx}"; fi
    fi
    if [[ -n "${ca}" ]]; then
        if [[ -z "${WORST_CXXABI}" ]] || is_over "${ca}" "${WORST_CXXABI}"; then WORST_CXXABI="${ca}"; fi
    fi
    if [[ -n "${gc}" ]]; then
        if [[ -z "${WORST_GCC}" ]] || is_over "${gc}" "${WORST_GCC}"; then WORST_GCC="${gc}"; fi
    fi

    line=""
    if [[ -n "${g}"  ]] && is_over "${g}"  "${GLIBC_LIMIT}";   then line+=" GLIBC_${g}";   fi
    if [[ -n "${gx}" ]] && is_over "${gx}" "${GLIBCXX_LIMIT}"; then line+=" GLIBCXX_${gx}"; fi
    if [[ -n "${ca}" ]] && is_over "${ca}" "${CXXABI_LIMIT}";  then line+=" CXXABI_${ca}";  fi
    if [[ -n "${gc}" ]] && is_over "${gc}" "${GCC_LIMIT}";     then line+=" GCC_${gc}";     fi
    if [[ -n "${line}" ]]; then
        BAD+=("${rel}  →${line}")
        FAIL=1
    fi
done

echo
info "扫描了 ${#FILES[@]} 个 ELF"
printf '  实测最高：GLIBC %s | GLIBCXX %s | CXXABI %s | GCC %s\n' \
       "${WORST_GLIBC:-无}" "${WORST_GLIBCXX:-无}" "${WORST_CXXABI:-无}" "${WORST_GCC:-无}"

if [[ ${FAIL} -ne 0 ]]; then
    red "❌ 超出 CentOS 8 / glibc 2.28 基线（这些文件会拖慢整个产物的下限）："
    for b in "${BAD[@]}"; do printf '\033[31m     %s\033[0m\n' "${b}"; done
    cat <<'EOF'

  常见原因与处置：
    * GLIBC_2.29+ 出现在 libtiff / libwebp / libsqlite3 / libopenjp2 / libgdcm*
      → 这些库不是从构建基座(glibc 2.28)拿的；把基座换成 Rocky/Alma 8
        （或 Debian 10）并让它们全部来自同一基座。
    * GLIBCXX_3.4.26+ 出现在 libgdcm*
      → 发行版 libgdcm 是用 GCC 9+ 编的。改为**源码构建 GDCM（GCC 8）**，
        或退一步让产物随包 libstdc++（会牺牲系统库互操作性，不推荐）。
    * CXXABI_1.3.12+
      → 某处用了 GCC 10+ 的 libstdc++；换成 GCC 8/9 构建。
EOF
    exit 1
fi

green "✅ 基线核查通过：全部 ELF 都在 CentOS 8 / glibc 2.28 能力范围内"
