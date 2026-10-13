# 运行库打包。
#
# 目的：绿色包解压即用 —— 目标机不需要预装 Qt / ONNX Runtime / GDCM / libtiff。
#
# 依赖收集用 CMake 3.21+ 自带的 file(GET_RUNTIME_DEPENDENCIES)：
#   读 ELF 的 DT_NEEDED（Windows 上读 PE 导入表），不依赖 ldd / dumpbin。
#   系统库（glibc、libstdc++、X11/GL 等）显式排除，必须用目标系统那份。
#
# 各平台策略：
#   Linux   —— 共享库收进 <prefix>/lib，Qt 插件进 <prefix>/lib/qt6/plugins，
#              再生成启动脚本 + qt.conf，并用 patchelf 写死 RPATH。
#   Windows —— windeployqt 已在 Install.cmake 里跑过；这里补 ONNX/GDCM 等 DLL。

include_guard(GLOBAL)

# ---------------------------------------------------------------------------
# Qt 安装路径：优先用 Qt 提供的 install-layout 信息，失败则问 qmake。
# ---------------------------------------------------------------------------
set(_weld_qt_plugins_dir "")
set(_weld_qt_lib_dir "")

if(DEFINED QT6_INSTALL_PREFIX AND DEFINED QT6_INSTALL_PLUGINS)
    set(_weld_qt_plugins_dir "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}")
    set(_weld_qt_lib_dir "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_LIBS}")
endif()

function(_weld_qt_query out_var query)
    if(NOT WELD_QT_QMAKE)
        find_program(WELD_QT_QMAKE NAMES qmake6 qmake)
        set(WELD_QT_QMAKE "${WELD_QT_QMAKE}" CACHE FILEPATH "Qt qmake（用于查询安装路径）")
    endif()
    if(WELD_QT_QMAKE)
        execute_process(COMMAND "${WELD_QT_QMAKE}" -query "${query}"
                        OUTPUT_VARIABLE _value OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    endif()
    set(${out_var} "${_value}" PARENT_SCOPE)
endfunction()

if(NOT EXISTS "${_weld_qt_plugins_dir}/platforms")
    _weld_qt_query(_weld_qt_plugins_dir QT_INSTALL_PLUGINS)
endif()
if(NOT EXISTS "${_weld_qt_lib_dir}")
    _weld_qt_query(_weld_qt_lib_dir QT_INSTALL_LIBS)
endif()

# 打包用搜索目录：Qt 库目录 + 依赖（ORT / GDCM / libtiff）所在目录。
set(_weld_bundle_search_dirs "")
if(_weld_qt_lib_dir)
    list(APPEND _weld_bundle_search_dirs "${_weld_qt_lib_dir}")
endif()
if(WELD_RUNTIME_SEARCH_DIRS)
    list(APPEND _weld_bundle_search_dirs ${WELD_RUNTIME_SEARCH_DIRS})
endif()
list(REMOVE_DUPLICATES _weld_bundle_search_dirs)

# ---------------------------------------------------------------------------
# Windows：补 ONNX Runtime / GDCM 等非 Qt 的 DLL。
# ---------------------------------------------------------------------------
if(WIN32)
    set(_weld_win_search_dirs "${_weld_bundle_search_dirs}")
    if(DEFINED QT6_INSTALL_PREFIX AND DEFINED QT6_INSTALL_BINS)
        list(APPEND _weld_win_search_dirs "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_BINS}")
    endif()
    if(VCPKG_INSTALLED_DIR)
        list(APPEND _weld_win_search_dirs
             "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
    endif()
    if(DEFINED ENV{VCPKG_ROOT} AND VCPKG_TARGET_TRIPLET)
        list(APPEND _weld_win_search_dirs
             "$ENV{VCPKG_ROOT}/installed/${VCPKG_TARGET_TRIPLET}/bin")
    endif()
    list(REMOVE_DUPLICATES _weld_win_search_dirs)

    # ⚠️ 这些路径会被 configure_file 原样塞进生成脚本里的字符串字面量。
    #    Windows 的反斜杠在 CMake 字符串里是转义符：C:\vcpkg → \v、C:\Users → \U
    #    都非法，直接 parse 失败。统一转正斜杠（CMake 在 Windows 上原生接受）。
    set(_weld_win_search_dirs_norm "")
    foreach(_weld_dir IN LISTS _weld_win_search_dirs)
        if(_weld_dir)
            file(TO_CMAKE_PATH "${_weld_dir}" _weld_dir)
            list(APPEND _weld_win_search_dirs_norm "${_weld_dir}")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _weld_win_search_dirs_norm)

    # ORT 的 DLL 要显式随包（见 .in 里的说明），先把路径规整成正斜杠，
    # 免得 C:\... 的反斜杠在生成脚本里变成非法转义。
    if(WELD_ORT_DLL)
        file(TO_CMAKE_PATH "${WELD_ORT_DLL}" WELD_ORT_DLL)
    endif()

    set(WELD_BUNDLE_SEARCH_DIRS "${_weld_win_search_dirs_norm}")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/BundleRuntimeWindows.cmake.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/weld_bundle_runtime.cmake"
                   @ONLY)
    install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/weld_bundle_runtime.cmake")
endif()

# ---------------------------------------------------------------------------
# Linux：共享库 + Qt 插件 + 启动脚本。
# ---------------------------------------------------------------------------
if(UNIX AND NOT APPLE)
    # Qt 运行时插件。platforms / imageformats 是硬需求，
    # 少一个就是「找不到 xcb 插件」或「png 解不开」。
    #
    # ⚠️ wayland-* 三个目录**必须收**，否则原生 Wayland 会话下起不来：
    #    platforms/libqwayland-generic.so 只是「平台插件」外壳，真正干活的
    #    shell 集成（xdg-shell / wl-shell / …）在 wayland-shell-integration/ 里。
    #    只收 platforms 会得到「No shell integration named "xdg-shell" found」
    #    → qFatal → SIGABRT（Qt 不会自动退回 xcb）。桌面集成件同理在
    #    wayland-decoration-client/，EGL 客户端缓冲在
    #    wayland-graphics-integration-client/。
    #    if(EXISTS) 兜底，Qt 版本里没有这些目录时自动跳过。
    set(_weld_qt_plugin_subdirs
        platforms imageformats iconengines platformthemes
        styles xcbglintegrations tls networkinformation generic
        wayland-shell-integration wayland-graphics-integration-client
        wayland-decoration-client)

    set(_weld_plugin_count 0)
    foreach(_sub IN LISTS _weld_qt_plugin_subdirs)
        if(EXISTS "${_weld_qt_plugins_dir}/${_sub}")
            install(DIRECTORY "${_weld_qt_plugins_dir}/${_sub}/"
                    DESTINATION "${CMAKE_INSTALL_LIBDIR}/qt6/plugins/${_sub}"
                    FILES_MATCHING PATTERN "*.so")
            math(EXPR _weld_plugin_count "${_weld_plugin_count} + 1")
        endif()
    endforeach()

    if(_weld_plugin_count EQUAL 0)
        message(WARNING
            "没找到任何 Qt 插件目录（推断值：'${_weld_qt_plugins_dir}'）。\n"
            "  产物将缺少 platforms/imageformats 插件，无法启动。\n"
            "  用 -DWELD_QT_QMAKE=<Qt>/bin/qmake 或直接跑 qmake -query 核对。")
    elseif(NOT EXISTS "${_weld_qt_plugins_dir}/platforms/libqxcb.so")
        message(WARNING "Qt 插件目录里没有 platforms/libqxcb.so —— 确认构建环境是 Linux 桌面版 Qt")
    endif()

    # exe 的 install RPATH：直接跑 bin/weldinspector 时也能找到 lib/。
    set_target_properties(weldinspector PROPERTIES
        INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
    if(TARGET weldinspector_console)
        set_target_properties(weldinspector_console PROPERTIES
            INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
    endif()

    # qt.conf：让 Qt 自己去 <prefix>/lib/qt6/plugins 找插件，
    # 不依赖启动脚本设环境变量。
    #
    # ⚠️ **必须生成到 package/ 子目录，不能生成到二进制根目录。**
    #    Qt 会自动读取「可执行文件同目录下的 qt.conf」，于是把
    #    qt.conf 放在 build/ 根上会让开发期直接跑 ./build/weldinspector
    #    时，Qt 把插件搜索路径强行指向 ../lib/qt6/plugins —— 那个目录在
    #    开发树上根本不存在，于是：
    #        qt.qpa.plugin: Could not find the Qt platform plugin "offscreen" in ""
    #        → qFatal → SIGABRT（--selftest / 单元测试全崩）
    #    install() 规则用的是文件路径，放子目录完全不影响安装结果。
    set(WELD_QT_PLUGIN_RELATIVE "${CMAKE_INSTALL_LIBDIR}/qt6/plugins")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/packaging/linux/qt.conf.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/package/qt.conf" @ONLY)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/package/qt.conf"
            DESTINATION ${CMAKE_INSTALL_BINDIR})

    # 启动脚本（绿色包的主入口）。
    #
    # ⚠️ 同样放 package/ 子目录：脚本会 `cd` 到脚本所在目录去推导
    #    bin/ 的位置，直接放 build/ 根上会让它算错。
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/packaging/linux/run-weldinspector.sh.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/package/weldinspector.sh" @ONLY)
    install(PROGRAMS "${CMAKE_CURRENT_BINARY_DIR}/package/weldinspector.sh"
            DESTINATION . RENAME weldinspector.sh)
    install(PROGRAMS "${CMAKE_CURRENT_BINARY_DIR}/package/weldinspector.sh"
            DESTINATION . RENAME "启动焊缝智能评片系统.sh")

    # patchelf：可选。有的话给所有随包 .so 写死 RPATH，彻底不依赖
    # LD_LIBRARY_PATH（Qt 插件是 dlopen 进来的，不会继承 exe 的 RPATH）。
    find_program(WELD_PATCHELF patchelf)
    set(WELD_BUNDLE_SEARCH_DIRS "${_weld_bundle_search_dirs}")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/BundleRuntimeLinux.cmake.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/weld_bundle_linux.cmake" @ONLY)
    install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/weld_bundle_linux.cmake")
endif()
