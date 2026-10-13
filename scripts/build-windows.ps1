# 焊缝智能评片系统 —— Windows 一键构建 + 打包（MSVC + vcpkg + NSIS + Qt windeployqt）。
#
# 前置条件（缺一不可）：
#   * Visual Studio 2022（含「使用 C++ 的桌面开发」）
#   * CMake 3.21+（VS 自带或独立安装）
#   * NSIS 3.x（makensis.exe 在 PATH 中）—— 生成 .exe 安装包必须
#   * Qt 6.5+ MSVC 2019/2022 64-bit（官方 Installer 安装）
#   * vcpkg，且已设置环境变量 VCPKG_ROOT
#   * 解压好的 ONNX Runtime Windows 包：
#       https://github.com/microsoft/onnxruntime/releases
#       下载 onnxruntime-win-x64-<版本>.zip 解压，用 -OrtDir 指向
#
# 用法（在仓库根目录）：
#   ./scripts/build-windows.ps1 -OrtDir C:\deps\onnxruntime-win-x64-1.20.1 `
#                               -QtDir  C:\Qt\6.5.3\msvc2019_64
#
# 产物：build/windows/dist/WeldInspector-<版本>-win64.exe（NSIS 安装包）
#       build/windows/dist/WeldInspector-<版本>-win64.zip（绿色版）

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$OrtDir,

    [string]$QtDir = "C:\Qt\6.5.3\msvc2019_64",

    [string]$VcpkgRoot = $env:VCPKG_ROOT,

    [string]$BuildDir = "build/windows",

    [switch]$SkipTests
)

$ErrorActionPreference = "Stop"

function Info($msg) { Write-Host "==> $msg" -ForegroundColor Cyan }
function Fail($msg) { Write-Host $msg -ForegroundColor Red; exit 1 }

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path

# ---------------------------------------------------------------------------
# 前置检查
# ---------------------------------------------------------------------------
if (-not (Test-Path $OrtDir)) { Fail "-OrtDir 不存在：$OrtDir" }
if (-not (Test-Path (Join-Path $OrtDir "include/onnxruntime_cxx_api.h"))) {
    Fail "$OrtDir 下找不到 include/onnxruntime_cxx_api.h —— 确认是 onnxruntime-win-x64 包"
}
if (-not (Test-Path $QtDir)) { Fail "-QtDir 不存在：$QtDir" }
if (-not (Test-Path (Join-Path $QtDir "bin/windeployqt.exe"))) {
    Fail "$QtDir\bin\windeployqt.exe 不存在 —— 确认装的是 MSVC 版 Qt6"
}
if (-not $VcpkgRoot) { Fail "未设置 VCPKG_ROOT，或用 -VcpkgRoot 指定" }
if (-not (Test-Path (Join-Path $VcpkgRoot "scripts/buildsystems/vcpkg.cmake"))) {
    Fail "VCPKG_ROOT 下找不到 vcpkg.cmake：$VcpkgRoot"
}
if (-not (Get-Command makensis.exe -ErrorAction SilentlyContinue)) {
    Write-Host "警告：PATH 里没有 makensis.exe，将只出 ZIP 绿色版，不出 .exe 安装包" -ForegroundColor Yellow
    $script:HaveNsis = $false
} else {
    $script:HaveNsis = $true
}

# ---------------------------------------------------------------------------
# 配置（vcpkg 清单模式会自动装 gdcm / tiff / sqlite3 / nlohmann-json）
# ---------------------------------------------------------------------------
Info "配置"
$cmakeArgs = @(
    "-S", $Root,
    "-B", (Join-Path $Root $BuildDir),
    "-G", "Visual Studio 17 2022",
    "-A", "x64",
    "-DCMAKE_PREFIX_PATH=$QtDir;$OrtDir",
    "-DCMAKE_TOOLCHAIN_FILE=$(Join-Path $VcpkgRoot 'scripts/buildsystems/vcpkg.cmake')",
    "-DORT_INCLUDE_DIR=$(Join-Path $OrtDir 'include')",
    "-DORT_LIBRARY=$(Join-Path $OrtDir 'lib/onnxruntime.lib')",
    "-DWELD_PACKAGE=ON",
    "-DWELD_WITH_CONSOLE=ON"
)
if ($SkipTests) { $cmakeArgs += "-DWELD_BUILD_TESTS=OFF" } else { $cmakeArgs += "-DWELD_BUILD_TESTS=ON" }

cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) { Fail "CMake 配置失败" }

# ---------------------------------------------------------------------------
# 编译
# ---------------------------------------------------------------------------
Info "编译"
cmake --build (Join-Path $Root $BuildDir) --config Release --parallel
if ($LASTEXITCODE -ne 0) { Fail "编译失败" }

# ---------------------------------------------------------------------------
# 测试
# ---------------------------------------------------------------------------
if (-not $SkipTests) {
    Info "单元测试 + 冒烟"
    $env:QT_QPA_PLATFORM = "offscreen"
    # Windows 上测试进程要靠 PATH 找 Qt / ONNX Runtime 的运行库（Linux 走 RPATH）。
    $env:Path = "$QtDir\bin;$(Join-Path $OrtDir 'lib');$env:Path"
    # ⚠️ 脚本顶上 $ErrorActionPreference="Stop"：native 程序写到 stderr 的
    #    任何一行（例如失败时的 "Errors while running CTest"）都会让 PS 5.1
    #    当成致命错误直接中断。这里临时放宽，成败改由退出码判定。
    $prevEap = $ErrorActionPreference; $ErrorActionPreference = "Continue"
    ctest --test-dir (Join-Path $Root $BuildDir) -C Release --output-on-failure
    $testCode = $LASTEXITCODE
    $ErrorActionPreference = $prevEap
    if ($testCode -ne 0) { Fail "测试失败" }
    Remove-Item Env:\QT_QPA_PLATFORM
}

# ---------------------------------------------------------------------------
# 打包
# ---------------------------------------------------------------------------
$generators = if ($script:HaveNsis) { @("NSIS", "ZIP") } else { @("ZIP") }
Info ("打包：" + ($generators -join ", "))
$dist = Join-Path $Root "$BuildDir/dist"
New-Item -ItemType Directory -Force -Path $dist | Out-Null
# CPack 会把「NSIS 与 CPACK_INCLUDE_TOPLEVEL_DIRECTORY 不兼容」这类提示写到
# stderr（只是提示，CPack 会自行复位为 0）。同样不能用 Stop 打断。
$prevEap = $ErrorActionPreference; $ErrorActionPreference = "Continue"
cpack --config (Join-Path $Root "$BuildDir/CPackConfig.cmake") -B $dist -G ($generators -join ";")
$packCode = $LASTEXITCODE
$ErrorActionPreference = $prevEap
if ($packCode -ne 0) { Fail "CPack 打包失败" }

Info "产物"
Get-ChildItem $dist | ForEach-Object { Write-Host "    $($_.Name)  ($([math]::Round($_.Length/1MB,1)) MB)" }
