# 开发期部署（Windows）—— 让构建目录像安装包一样自带运行库。
#
# 背景：安装包由 Install.cmake（windeployqt）与 BundleRuntimeWindows.cmake.in
# 收集 Qt 运行库 / 插件与 onnxruntime.dll。**开发构建产物不做这两步**，于是
#   * 直接跑 build/.../Release/weldinspector.exe 会报
#       "no Qt platform plugin could be initialized"（找不到平台插件）；或
#   * 一旦用到 ORT 就崩 —— C:\Windows\System32 里 Windows 自带的
#     onnxruntime.dll 会抢先被加载（API 版本与官方包不一致）。
# 这里在 POST_BUILD 补上同样的部署，使「工程里直接跑」与安装包行为一致。
#
# 关掉：-DWELD_DEV_DEPLOY=OFF（例如 CI 只想编译、不想往构建目录拷几十 MB 的 Qt）。
#
# ⚠️ 只做「补齐」，不做「清理」：目标目录里已经存在平台插件时跳过 windeployqt，
#    增量构建保持秒级。要强制重新部署，删掉目标目录里的 platforms/ 即可。
include_guard(GLOBAL)

option(WELD_DEV_DEPLOY
    "Windows 开发期自动把 Qt 运行库/插件与 onnxruntime.dll 部署到构建目录"
    ON)

if(NOT WIN32)
    set(WELD_DEV_DEPLOY_STATUS "不适用（非 Windows）")
    return()
endif()

if(NOT WELD_DEV_DEPLOY)
    set(WELD_DEV_DEPLOY_STATUS "关闭（WELD_DEV_DEPLOY=OFF）")
    return()
endif()

# windeployqt 查找逻辑与 Install.cmake 共用同一个缓存变量，避免各查各的。
set(WELD_WINDEPLOYQT "" CACHE FILEPATH "windeployqt 可执行文件路径（留空自动查找）")
# Qt 6.5+ 提供 Qt6::windeployqt 导入目标，最省事。
if(NOT WELD_WINDEPLOYQT AND TARGET Qt6::windeployqt)
    get_target_property(WELD_WINDEPLOYQT Qt6::windeployqt IMPORTED_LOCATION)
endif()
if(NOT WELD_WINDEPLOYQT)
    find_program(WELD_WINDEPLOYQT NAMES windeployqt windeployqt.exe
        HINTS "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_BINS}"
              "${Qt6_DIR}/../../../bin")
endif()

if(NOT WELD_WINDEPLOYQT)
    set(WELD_DEV_DEPLOY_STATUS "禁用（未找到 windeployqt）")
    message(WARNING
        "WELD_DEV_DEPLOY 已开启但找不到 windeployqt —— 开发构建产物仍缺 Qt 运行库，\n"
        "  直接运行会报「找不到平台插件」。用 -DWELD_WINDEPLOYQT=<Qt>/bin/windeployqt.exe 指定。")
    return()
endif()

# ⚠️ 反斜杠在 CMake 字符串里是转义符（C:\Qt → \Q 非法），写进生成脚本前
#    必须统一转成正斜杠（CMake 在 Windows 上原生接受）。
file(TO_CMAKE_PATH "${WELD_WINDEPLOYQT}" _weld_dev_wdq)
set(_weld_dev_ort "")
if(WELD_ORT_DLL AND EXISTS "${WELD_ORT_DLL}")
    file(TO_CMAKE_PATH "${WELD_ORT_DLL}" _weld_dev_ort)
endif()

# 与安装包同一份 qt.conf（Plugins = .）：强制插件只从 exe 同目录找，
# 不依赖打包机/开发机上恰好装着的那个 Qt 安装目录。
set(_weld_dev_qtconf
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/qt.conf")
file(TO_CMAKE_PATH "${_weld_dev_qtconf}" _weld_dev_qtconf)

# Qt 的平台插件源目录：windeployqt 默认只摆 qwindows.dll，但 --selftest 走
# offscreen（见 main.cpp），所以还要手工补 qoffscreen/qminimal。优先用 Qt
# 安装布局信息，取不到就从 windeployqt 的位置推 ../plugins/platforms。
set(_weld_dev_qt_platforms "")
if(DEFINED QT6_INSTALL_PREFIX AND DEFINED QT6_INSTALL_PLUGINS)
    set(_weld_dev_qt_platforms "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}/platforms")
endif()
if(NOT EXISTS "${_weld_dev_qt_platforms}")
    get_filename_component(_weld_dev_wdq_bin "${WELD_WINDEPLOYQT}" DIRECTORY)
    set(_weld_dev_qt_platforms "${_weld_dev_wdq_bin}/../plugins/platforms")
endif()
file(TO_CMAKE_PATH "${_weld_dev_qt_platforms}" _weld_dev_qt_platforms)

set(WELD_DEV_WINDEPLOYQT "${_weld_dev_wdq}")
set(WELD_DEV_ORT_DLL "${_weld_dev_ort}")
set(WELD_DEV_QTCONF "${_weld_dev_qtconf}")
set(WELD_DEV_QT_PLATFORMS "${_weld_dev_qt_platforms}")
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/DeployDevWindows.cmake.in"
               "${CMAKE_CURRENT_BINARY_DIR}/weld_dev_deploy.cmake" @ONLY)

# 两个 exe（weldinspector / weldinspector_console）输出到同一目录，部署一次即可。
# 挂在 weldinspector 上；INSTALL / CPack 仍按 Install.cmake 各自部署到安装树。
add_custom_command(TARGET weldinspector POST_BUILD
    COMMAND "${CMAKE_COMMAND}"
            -DTARGET_DIR=$<TARGET_FILE_DIR:weldinspector>
            -DCONFIG=$<CONFIG>
            -P "${CMAKE_CURRENT_BINARY_DIR}/weld_dev_deploy.cmake"
    COMMENT "部署 Qt 运行库/插件与 ORT DLL 到构建目录（开发期）"
    VERBATIM)

set(WELD_DEV_DEPLOY_STATUS "开启（windeployqt + 平台插件 + qt.conf + ORT DLL）")
