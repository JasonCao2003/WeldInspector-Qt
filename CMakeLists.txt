cmake_minimum_required(VERSION 3.21)

project(WeldInspector
    VERSION 1.3.1
    DESCRIPTION "焊缝智能评片系统（单机版）"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC OFF)

set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(WELD_WITH_CONSOLE "Build a second executable that keeps stdout (debug build)" ON)
option(WELD_BUILD_TESTS   "Build unit / smoke tests" ON)
option(WELD_WITH_MODEL    "Bundle the .onnx into the install tree" OFF)
# 打包模式：把「部署时会静默坏掉」的问题升级成硬错误（缺 windeployqt、
# 缺 GDCM、缺运行库收集等）。开发时保持 OFF，免得本机跑不起来。
option(WELD_PACKAGE       "Strict checks for a shippable package" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(WeldDependencies)

# ---------------------------------------------------------------------------
# weldcore —— 与界面无关的业务内核（decode / preprocess / infer / rules /
#             labelme / db）。CLI 与 GUI 都链接它，保证两条路径行为一致。
# ---------------------------------------------------------------------------
add_library(weldcore STATIC
    src/app/paths.cpp
    src/app/logging.cpp
    src/app/config.cpp
    src/app/ui_settings.cpp
    src/app/cli.cpp
    src/core/decode.cpp
    src/core/dicom_probe.cpp
    src/core/preprocess.cpp
    src/core/infer.cpp
    src/core/weld_locator.cpp
    src/core/aaclip.cpp
    src/core/rules.cpp
    src/core/labelme_json.cpp
    src/core/review_document.cpp
    src/core/model_install.cpp
    src/core/selftest.cpp
    src/db/database.cpp
    src/db/repository.cpp
    src/db/seed.cpp
)

target_include_directories(weldcore
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/src
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/resources
)

target_link_libraries(weldcore
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Network
        WELD::SQLite
        nlohmann_json::nlohmann_json
    PRIVATE
        WELD::TIFF
        WELD::GDCM
        WELD::ONNXRUNTIME
)

target_compile_definitions(weldcore PRIVATE
    WELD_SCHEMA_SQL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/resources/schema.sql"
    # 资源目录（开发运行 / 源码树）。打包后走 appDir() 与 share/ 目录。
    WELD_RESOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/resources"
)

# 解码器的可选依赖开关（缺失时走明确的回退路径而不是静默出错）。
#
# ⚠️ 这两个宏必须是 **PUBLIC**，不能 PRIVATE：测试与 GUI 直接调用
#    core/decode.h，而 decode.cpp 内部用这两个宏决定走 GDCM / libtiff
#    还是回退路径。宏只对 weldcore 私有时，测试会看到「未启用 GDCM」，
#    于是 dicomProbeDecodes 静默 QSKIP —— **装了 GDCM 也测不到 .dcm**。
target_compile_definitions(weldcore PUBLIC
    WELD_HAVE_GDCM=${WELD_HAVE_GDCM}
    WELD_HAVE_TIFF=${WELD_HAVE_TIFF}
)

if(MSVC)
    target_compile_options(weldcore PRIVATE /W3 /utf-8 /Zc:__cplusplus)
    target_compile_definitions(weldcore PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    target_compile_options(weldcore PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# ---------------------------------------------------------------------------
# weldgui —— 界面层。仅 GUI 可执行文件需要，core 不依赖 Qt Widgets。
# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
# weldgui —— 界面层。仅 GUI 可执行文件需要，core 不依赖 Qt Widgets。
#
# 目录 src/dr/ 是 **DR 评片子系统**（工业射线评片软件，Prompt 里程碑 M1~M7）。
# 它与既有 weldcore 的关系：
#   * 推理路径 —— weldcore/core/decode.cpp，输出 8bit RGB 喂 ONNX；
#   * 评片路径 —— src/dr/core/ImageData.cpp，保留 16bit 原始灰度。
# 两者是同一份像素的两种降维，**不要互相替代**：评片的吸管与电子黑度计
# 需要真实灰度值，8bit 已经丢掉了。
#
# 分层铁律（Prompt §二）：
#   src/dr/core/ 与 src/dr/io/ 不得 include <QtWidgets>；
#   src/dr/ui/     不得直接调 GDCM / DCMTK（解码一律经 src/dr/io/RawDecoder）。
#
# 定位：**人工复核**，不是独立的评片软件。
#   影像只能来自 AI 检测入库的结果（Repository::listImages），不提供
#   「直接打开文件夹评阅」的入口 —— 复核的对象必须是已检出的缺陷。
#   因此 dr/ui/ 下**没有**目录扫描 / 文件树那一套。
# ---------------------------------------------------------------------------
add_library(weldgui STATIC
    src/ui/fonts.cpp
    src/ui/image_view.cpp
    src/ui/infer_palette.cpp
    src/ui/export_options_dialog.cpp
    src/ui/table_utils.cpp
    src/ui/workers.cpp
    src/ui/main_window.cpp
    src/ui/pages/detection_page.cpp
    src/ui/pages/review_page.cpp
    src/ui/pages/history_page.cpp
    src/ui/pages/logs_page.cpp
    src/ui/pages/settings_page.cpp
    src/dr/core/ImageData.cpp
    src/dr/core/WindowLevelLut.cpp
    src/dr/core/Densitometer.cpp
    src/dr/core/PixelSpacing.cpp
    src/dr/core/Geometry.cpp
    src/dr/io/ImageExporter.cpp
    src/dr/io/RawDecoder.cpp
    src/dr/model/DefectOverlay.cpp
    src/dr/ui/Theme.cpp
    src/dr/ui/canvas/CanvasOverlayItem.cpp
    src/dr/ui/IconFactory.cpp
    src/dr/ui/ImageCanvas.cpp
    src/dr/ui/PropertyPanel.cpp
    src/dr/ui/TagViewerDialog.cpp
    src/dr/ui/ToolBarBuilder.cpp
    src/ui/review/DefectFields.cpp
    src/ui/review/DefectEditDialog.cpp
    src/ui/review/DefectPanel.cpp
    src/ui/review/ReviewImageLoader.cpp
    src/ui/shortcut_manager.cpp
)

target_include_directories(weldgui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(weldgui PUBLIC weldcore Qt6::Widgets Qt6::Gui)

# dr/io/RawDecoder.cpp 直接 include GDCM 头文件（它就是 DICOM 解码器），
# 所以 weldgui 必须自己拿到 include 路径与库 —— 不能只靠 weldcore 传递。
# WELD_HAVE_GDCM 必须是 **PUBLIC**：缺 GDCM 时 RawDecoder 走位图回退，
# 而测试要用它判断该不该 QSKIP。
target_link_libraries(weldgui PRIVATE WELD::GDCM)
target_compile_definitions(weldgui PUBLIC
    WELD_HAVE_GDCM=${WELD_HAVE_GDCM}
)

# ---------------------------------------------------------------------------
# 可执行文件
# ---------------------------------------------------------------------------
# 正式版：Windows GUI 子系统（无 stdout），结果一律走 --output 文件出口。
add_executable(weldinspector WIN32 src/main.cpp)
target_link_libraries(weldinspector PRIVATE weldgui)

# 调试版：保留控制台，供现场 / CI 看 stdout。
if(WELD_WITH_CONSOLE)
    if(WIN32)
        add_executable(weldinspector_console src/main.cpp)
        target_link_libraries(weldinspector_console PRIVATE weldgui)
        set_target_properties(weldinspector_console PROPERTIES OUTPUT_NAME weldinspector_console)
    else()
        # 非 Windows 下 WIN32 属性无效，直接复用同一个二进制。
    endif()
endif()

# Windows：exe 图标 + 版本信息。没有这段，产物是白板图标，属性里也没有版本号。
if(WIN32)
    set(WELD_ICON_FILE "${CMAKE_CURRENT_SOURCE_DIR}/assets/weld_inspector.ico")
    set(WELD_RC_TEMPLATE "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/weldinspector.rc.in")
    if(EXISTS "${WELD_RC_TEMPLATE}" AND EXISTS "${WELD_ICON_FILE}")
        # rc.exe 对正斜杠支持不稳，统一成 Windows 本地写法（反斜杠）。
        file(TO_NATIVE_PATH "${WELD_ICON_FILE}" WELD_ICON_FILE)
        # ⚠️ 但 rc.exe 又把字符串里的反斜杠当转义符：`\a` 会变成 0x07，于是
        #    形如 ...\assets\... 的路径被写坏、报 RC2135 file not found。
        #    所以喂给 .rc 的路径必须把每个 \ 写成 \\。
        string(REPLACE "\\" "\\\\" WELD_ICON_FILE_RC "${WELD_ICON_FILE}")
        configure_file("${WELD_RC_TEMPLATE}" "${CMAKE_CURRENT_BINARY_DIR}/weldinspector.rc" @ONLY)
        target_sources(weldinspector PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/weldinspector.rc")
        if(TARGET weldinspector_console)
            target_sources(weldinspector_console PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/weldinspector.rc")
        endif()
    else()
        message(WARNING "缺少 ${WELD_RC_TEMPLATE} 或 ${WELD_ICON_FILE} —— Windows 产物将没有图标与版本信息")
    endif()
endif()

# ---------------------------------------------------------------------------
# 开发期部署（Windows）
# 把 Qt 运行库/插件与 onnxruntime.dll 摆到**构建目录**，让「工程里直接跑」
# 与安装包行为一致 —— 否则会报「找不到 Qt 平台插件」，或踩到 System32 里
# Windows 自带的 onnxruntime.dll。见 cmake/DevDeploy.cmake。
# ---------------------------------------------------------------------------
include(cmake/DevDeploy.cmake)

# ---------------------------------------------------------------------------
# 测试
# ---------------------------------------------------------------------------
if(WELD_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# 安装
# ---------------------------------------------------------------------------
include(GNUInstallDirs)

install(TARGETS weldinspector
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(TARGET weldinspector_console)
    install(TARGETS weldinspector_console RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(FILES README.md DESTINATION ${CMAKE_INSTALL_DOCDIR} OPTIONAL)

# 资源 / 依赖 / 平台特有的安装规则。必须在 include(CPack) 之前展开，
# 否则 CPack 生成的 cmake_install.cmake 里缺这些规则。
include(cmake/Install.cmake)
include(cmake/BundleRuntime.cmake)
include(cmake/Packaging.cmake)

message(STATUS "")
message(STATUS "  焊缝智能评片系统 ${PROJECT_VERSION}")
message(STATUS "  构建类型      : ${CMAKE_BUILD_TYPE}")
message(STATUS "  Qt            : ${Qt6_VERSION}")
message(STATUS "  ONNX Runtime  : ${WELD_ORT_STATUS}")
message(STATUS "  GDCM          : ${WELD_GDCM_STATUS}")
message(STATUS "  libtiff       : ${WELD_TIFF_STATUS}")
message(STATUS "  开发期部署    : ${WELD_DEV_DEPLOY_STATUS}")
message(STATUS "")
