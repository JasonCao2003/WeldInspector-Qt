cmake_minimum_required(VERSION 3.21)

project(WeldInspector
    VERSION 1.0.0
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
    src/app/language.cpp
    src/app/ui_settings.cpp
    src/app/cli.cpp
    src/core/decode.cpp
    src/core/dicom_probe.cpp
    src/core/preprocess.cpp
    src/core/infer.cpp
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
# 界面翻译（Prompt §八 M7）
#
# ⚠️ 不依赖 Qt6LinguistTools 的 CMake 包：系统的 qt6-base 不带它
#    （Arch 把语言工具放在单独的包 / 别的前缀下），`qt_add_translations()`
#    会直接 configure 失败。这里用 find_program 直接找 lupdate / lrelease，
#    找不到就**优雅降级** —— 程序照常构建运行，只是没有翻译。
#
# ⚠️ .ts 是**源文件**（含译文，要进版本库）；.qm 是**构建产物**，
#    生成到 build/translations/ 下，运行期由 AppLanguage::install() 从
#    <可执行文件目录>/translations 加载。
# ---------------------------------------------------------------------------
set(WELD_TS_FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/translations/weldinspector_zh_TW.ts
    ${CMAKE_CURRENT_SOURCE_DIR}/translations/weldinspector_en.ts)

# 语言工具的搜索位置。
#
# ⚠️ 系统的 qt6-base **不带** lupdate / lrelease（Arch 把语言工具放在
#    单独的 qt6-tools 包里），也不带 Qt6LinguistTools 这个 CMake 包。
#    所以只能自己按路径找。装了 qt6-tools 的机器走前几个 hint 即可命中。
#
# 找不到时可以用 `-DWELD_LRELEASE_EXECUTABLE=/path/to/lrelease` 显式指定。
set(WELD_LINGUIST_HINTS
    ${Qt6CoreTools_DIR}/../../../bin      # Qt 把工具装在 libexec/ 或 bin/ 下
    ${Qt6_DIR}/../../../bin
    /usr/lib/qt6/bin                      # Arch / Debian 的 Qt 工具目录
    /usr/lib/qt6
    /usr/local/lib/qt6/bin
    /opt/qt6/bin
    $ENV{QT6_TOOLS_DIR}
    $ENV{QT6_TOOLS_DIR}/bin
    $ENV{QT_HOST_BIN}
    $ENV{CONDA_PREFIX}/lib/qt6/bin)

# 有些环境（conda 的 qt6-main 包、uv/pip 装的 PySide6）把 Qt 工具放在
# 完全非标准的位置。这里用 $ENV{HOME} 做通配，**不写死用户名** ——
# 写死的话换个人 clone 下来就静默退化成「没有翻译」。
file(GLOB __weld_tool_candidates
     "$ENV{HOME}/miniconda3/pkgs/qt6-main-*/lib/qt6/bin"
     "$ENV{HOME}/anaconda3/pkgs/qt6-main-*/lib/qt6/bin"
     "$ENV{HOME}/miniconda3/envs/*/lib/qt6/bin"
     "$ENV{HOME}/.local/share/uv/tools/*/lib/python*/site-packages/PySide6")
list(APPEND WELD_LINGUIST_HINTS ${__weld_tool_candidates})
unset(__weld_tool_candidates)

find_program(WELD_LUPDATE_EXECUTABLE
             NAMES lupdate lupdate6 lupdate-qt6
             HINTS ${WELD_LINGUIST_HINTS})
find_program(WELD_LRELEASE_EXECUTABLE
             NAMES lrelease lrelease6 lrelease-qt6
             HINTS ${WELD_LINGUIST_HINTS})

# ⚠️ 校验版本。语言文件格式随 Qt 大版本变化，用 5.x 的 lrelease 编
#    6.x 的 .ts 会静默产出一份读不出来的 .qm —— 运行期表现为「切了语言
#    没反应」，排查起来毫无头绪。
if(WELD_LRELEASE_EXECUTABLE)
    execute_process(COMMAND ${WELD_LRELEASE_EXECUTABLE} -version
                    OUTPUT_VARIABLE __weld_lrelease_output
                    ERROR_VARIABLE __weld_lrelease_output
                    RESULT_VARIABLE __weld_lrelease_result)
    string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" __weld_lrelease_version
           "${__weld_lrelease_output}")
    if(__weld_lrelease_version AND NOT __weld_lrelease_version VERSION_EQUAL Qt6_VERSION)
        message(WARNING
            "lrelease 版本 ${__weld_lrelease_version} 与 Qt ${Qt6_VERSION} 不一致，"
            "生成的 .qm 可能无法加载。请用 -DWELD_LRELEASE_EXECUTABLE= 指定匹配的版本。")
    endif()
endif()

if(WELD_LRELEASE_EXECUTABLE)
    set(WELD_QM_DIR ${CMAKE_BINARY_DIR}/translations)
    file(MAKE_DIRECTORY ${WELD_QM_DIR})

    set(WELD_QM_FILES "")
    foreach(ts_file ${WELD_TS_FILES})
        if(NOT EXISTS ${ts_file})
            continue()
        endif()
        get_filename_component(ts_name ${ts_file} NAME_WE)
        set(qm_file ${WELD_QM_DIR}/${ts_name}.qm)
        add_custom_command(
            OUTPUT ${qm_file}
            COMMAND ${WELD_LRELEASE_EXECUTABLE} -removeidentical ${ts_file} -qm ${qm_file}
            DEPENDS ${ts_file}
            COMMENT "编译翻译 ${ts_name}.ts → .qm"
            VERBATIM)
        list(APPEND WELD_QM_FILES ${qm_file})
    endforeach()

    if(WELD_QM_FILES)
        add_custom_target(weld_translations ALL DEPENDS ${WELD_QM_FILES})
        add_dependencies(weldgui weld_translations)
        install(FILES ${WELD_QM_FILES} DESTINATION ${CMAKE_INSTALL_BINDIR}/translations)
    endif()

    # 手动目标：从源码重新提取 .ts。**不进 ALL** —— 它会重写源文件，
    # 而每次构建都改一次版本库里的文件是最烦人的那种「脏工作区」。
    if(WELD_LUPDATE_EXECUTABLE)
        file(GLOB_RECURSE WELD_TRANSLATABLE_SOURCES
             ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
             ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h)
        add_custom_target(translations
            COMMAND ${WELD_LUPDATE_EXECUTABLE}
                    -no-obsolete ${WELD_TRANSLATABLE_SOURCES}
                    -ts ${WELD_TS_FILES}
            COMMENT "从源码提取翻译（会重写 translations/*.ts）"
            VERBATIM)
    else()
        message(STATUS "未找到 lupdate，无法重新提取翻译（已有 .ts 仍会编译）")
    endif()
else()
    message(STATUS "未找到 lrelease，跳过界面翻译（程序照常构建，界面保持中文）")
    message(STATUS "  如需启用：装 qt6-tools，或指定 -DWELD_LRELEASE_EXECUTABLE=/path/to/lrelease")
endif()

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
message(STATUS "")