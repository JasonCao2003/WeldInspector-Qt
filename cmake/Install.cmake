# 安装布局。
#
# 目标：绿色目录 + 安装包两种形态共用同一套 install 规则。
#
# 运行库不手工复制：
#   Windows —— 先用 windeployqt 摆 Qt 运行库与插件（本文件），
#              再用 file(GET_RUNTIME_DEPENDENCIES) 收 ONNX/GDCM 等（BundleRuntime.cmake）。
#   Linux   —— 全部交给 BundleRuntime.cmake。
#
# 两平台产物都是「exe 在 bin/，资源在 share/weldinspector/」的 FHS 摆法，
# 与 AppPaths::resourcePath() 的候选路径一一对应。

# 资源：schema.sql。打包后走 AppPaths::resourcePath("schema.sql")，
# 即 <prefix>/share/weldinspector/resources/schema.sql。
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/src/resources/schema.sql
        DESTINATION ${CMAKE_INSTALL_DATADIR}/weldinspector/resources)

# 图标等静态资源（fonts 单独过滤，避免把无关文件带进来）。
# 落点 <prefix>/share/weldinspector/assets/，对应 resourcePath("assets/...").
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/assets/
        DESTINATION ${CMAKE_INSTALL_DATADIR}/weldinspector/assets
        PATTERN "fonts" EXCLUDE)

# 中文字体随包（OFL 协议，需附带许可证文本，见 LICENSES/）。
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/
        DESTINATION ${CMAKE_INSTALL_DATADIR}/weldinspector/assets/fonts
        FILES_MATCHING PATTERN "*.otf" PATTERN "*.ttf" PATTERN "*.ttc")

# 模型默认**不进包**（393MB，塞进去每次启动都被杀软扫一遍）。
# 需要整包时用 -DWELD_WITH_MODEL=ON。
if(WELD_WITH_MODEL)
    # OPTIONAL：models/ 不在仓库里（393MB 的大文件），没有时不报错。
    install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/models/
            DESTINATION ${CMAKE_INSTALL_DATADIR}/weldinspector/models
            FILES_MATCHING PATTERN "*.onnx" PATTERN "*.json"
            OPTIONAL)
endif()

# 第三方许可证与清单随包分发（Qt LGPL 要求提供）。
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/LICENSES/
        DESTINATION ${CMAKE_INSTALL_DATADIR}/weldinspector/LICENSES
        OPTIONAL)

# Linux：桌面集成（应用菜单项 + 图标）。绿色包解压即用，需要时再往里装。
if(UNIX AND NOT APPLE)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/packaging/linux/weldinspector.desktop
            DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/assets/weld_inspector.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps
            RENAME weldinspector.png)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/packaging/linux/安装说明.txt
            DESTINATION ${CMAKE_INSTALL_DATADIR}/weldinspector
            RENAME 安装说明.txt
            OPTIONAL)
endif()

# ---------------------------------------------------------------------------
# Windows：windeployqt 先把 Qt 运行库 + imageformats/platforms 插件摆到 bin/。
# 必须在这一步之后才能跑依赖收集，否则插件里的依赖（libQXcb 之类）扫不到。
# ---------------------------------------------------------------------------
if(WIN32)
    set(WELD_WINDEPLOYQT "" CACHE FILEPATH "windeployqt 可执行文件路径（留空自动查找）")

    if(NOT WELD_WINDEPLOYQT)
        # Qt 6.5+ 提供 Qt6::windeployqt 导入目标，最省事。
        if(TARGET Qt6::windeployqt)
            get_target_property(WELD_WINDEPLOYQT Qt6::windeployqt IMPORTED_LOCATION)
        endif()
    endif()
    if(NOT WELD_WINDEPLOYQT)
        find_program(WELD_WINDEPLOYQT NAMES windeployqt windeployqt.exe
            HINTS "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_BINS}"
                  "${Qt6_DIR}/../../../bin")
    endif()

    if(NOT WELD_WINDEPLOYQT)
        if(WELD_PACKAGE)
            message(FATAL_ERROR
                "打包模式（WELD_PACKAGE=ON）但找不到 windeployqt。\n"
                "  用 -DWELD_WINDEPLOYQT=<Qt>/bin/windeployqt.exe 手工指定，\n"
                "  或把 Qt 的 bin 目录加进 PATH。")
        else()
            message(WARNING
                "未找到 windeployqt：安装产物缺少 Qt 运行库与插件，"
                "部署前请手工补齐（或配置 -DWELD_WINDEPLOYQT=...）")
        endif()
    else()
        install(CODE "
            set(_weld_bindir \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}\")
            message(STATUS \"windeployqt --dir \${_weld_bindir}\")
            execute_process(
                COMMAND \"${WELD_WINDEPLOYQT}\"
                        --release
                        --no-translations
                        --no-system-d3d-compiler
                        --no-opengl-sw
                        --compiler-runtime
                        --dir \"\${_weld_bindir}\"
                        \"\${_weld_bindir}/weldinspector.exe\"
                RESULT_VARIABLE _weld_wdq_result)
            if(NOT _weld_wdq_result EQUAL 0)
                message(FATAL_ERROR \"windeployqt 失败（退出码 \${_weld_wdq_result}）\")
            endif()
        ")
    endif()
endif()
