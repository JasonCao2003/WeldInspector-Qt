#!/usr/bin/env bash
# 在没有完整 CMake 工程的情况下，直接编译并运行单元测试。
#
# 用途：core 层（weldcore）已能构建时，页面代码还没写完 / 正在改动时，
# 也要能立刻验证「规则、换算、labelme、日志、数据库」这些逻辑还对不对。
#
# 用法：scripts/run_core_tests.sh [build_dir]

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="${1:-${ROOT}/build}"
ORT_PREFIX="${ORT_PREFIX:-}"
OUT="/tmp/opencode/weld_core_tests"

CFLAGS=$(pkg-config --cflags Qt6Core Qt6Gui Qt6Widgets Qt6Network Qt6Test)
LIBS=$(pkg-config --libs Qt6Core Qt6Gui Qt6Widgets Qt6Network Qt6Test)

mkdir -p "${OUT}"
MOC=/usr/lib/qt6/moc
[[ -x "${MOC}" ]] || MOC="$(command -v moc)"

echo "==> 用 Qt6 moc 生成测试元对象代码（QTEST_MAIN + Q_OBJECT 都在 .cpp 里，"
echo "    所以 moc 直接作用于源文件，而不是某个头文件）"
"${MOC}" -I"${ROOT}/src" ${CFLAGS} "${ROOT}/tests/tst_core.cpp" -o "${OUT}/moc_tst_core.cpp"

# 测试类写在 .cpp 里。moc 的产物必须**在同一 TU 内、类定义之后**被包含，
# 否则生成的 CoreTest::qt_metacast 看不到类定义（AUTOMOC 做的事就是这个）。
# 所以这里把 `#include "tst_core.moc"` 换成 moc 产物的真实内容。
echo "==> 把 #include \"*.moc\" 就地展开成 moc 产物"
python3 - "$ROOT/tests/tst_core.cpp" "${OUT}/moc_tst_core.cpp" "${OUT}/tst_core.cpp" <<'PY'
import io, sys
src, moc, dst = sys.argv[1], sys.argv[2], sys.argv[3]
text = io.open(src, encoding='utf-8').read()
body = io.open(moc, encoding='utf-8').read()
needle = '#include "tst_core.moc"'
if needle not in text:
    raise SystemExit("找不到 %s —— 测试文件结构变了，需要同步更新本脚本" % needle)
io.open(dst, 'w', encoding='utf-8').write(text.replace(needle, body))
PY

echo "==> 编译 tst_core"
g++ -std=c++17 -fPIC -O1 -w \
    -DWELD_HAVE_GDCM=0 -DWELD_HAVE_TIFF=0 \
    -DWELD_RESOURCE_DIR="\"${ROOT}/src/resources\"" \
    ${CFLAGS} -I"${ROOT}/src" \
    "${OUT}/tst_core.cpp" \
    "${BUILD}/libweldcore.a" \
    -o "${OUT}/tst_core" \
    ${LIBS} -lsqlite3 -lonnxruntime

echo "==> 运行"
# ⚠️ "$@" 已经是 build 目录（被 BUILD 参数吃掉了），不能当成测试名传给 QtTest，
#    否则会被当成「不存在的测试函数」而报 FAIL。
QT_QPA_PLATFORM=offscreen "${OUT}/tst_core"