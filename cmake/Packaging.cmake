# CPack：Windows 出 NSIS 安装包 + 绿色 ZIP，Linux 出自包含绿色 tar.gz。
#
# 产物：
#   WeldInspector-<版本>-win64.exe   一键安装（NSIS，中文界面）
#   WeldInspector-<版本>-win64.zip   免安装绿色版
#   WeldInspector-<版本>-linux-<架构>.tar.gz   解压即用绿色版
#
# ⚠️ 运行库（Qt / ONNX Runtime / GDCM / libtiff）由 Install.cmake 与
#    BundleRuntime.cmake 在 install 阶段收集，本文件只管打包外壳。

set(CPACK_PACKAGE_NAME "WeldInspector")
set(CPACK_PACKAGE_VENDOR "WeldInspector")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "焊缝智能评片系统（单机版）")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "焊缝智能评片系统")
set(CPACK_PACKAGE_CONTACT "WeldInspector")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSES/LICENSE.txt")
set(CPACK_PACKAGE_DESCRIPTION_FILE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSES/description.txt")
# 让 CPack 在文件名 / 路径里正确处理中文与空格。
set(CPACK_VERBATIM_VARIABLES ON)
# 归档解压后只有一个顶层目录，不会撒一地。
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)

if(WIN32)
    set(CPACK_GENERATOR "NSIS;ZIP")
    # 安装程序里用到的 exe 名 + 开始菜单里显示的名字。
    # 格式：<exe 名>;<显示名>（CPack 文档：CPACK_PACKAGE_EXECUTABLES）。
    set(CPACK_PACKAGE_EXECUTABLES "weldinspector" "焊缝智能评片系统")

    set(CPACK_NSIS_PACKAGE_NAME "焊缝智能评片系统 v${PROJECT_VERSION}")
    set(CPACK_NSIS_DISPLAY_NAME "焊缝智能评片系统")
    set(CPACK_NSIS_INSTALL_ROOT "$PROGRAMFILES64")
    set(CPACK_NSIS_MODIFY_PATH OFF)
    # exe 装在 bin/（与 AppPaths::resourcePath() 的相对布局一致）。
    set(CPACK_NSIS_EXECUTABLES_DIRECTORY "bin")
    # Program Files 下只有运行数据需要允许普通用户写入。
    # 使用内置 Users 组的 SID，兼容不同语言的 Windows。
    set(CPACK_NSIS_EXTRA_INSTALL_COMMANDS [=[
        CreateDirectory "$INSTDIR\data"
        nsExec::ExecToLog '"$SYSDIR\icacls.exe" "$INSTDIR\data" /grant "*S-1-5-32-545:(OI)(CI)M" /L'
        Pop $0
        StrCmp $0 "0" +2
        MessageBox MB_OK|MB_ICONEXCLAMATION "无法设置数据目录写入权限：$INSTDIR\data"
    ]=])
    set(CPACK_NSIS_MENU_LINKS "焊缝智能评片系统" "bin/weldinspector.exe")
    set(CPACK_NSIS_UNINSTALL_NAME "卸载焊缝智能评片系统")
    set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
    set(CPACK_NSIS_URL_INFO_ABOUT "https://example.invalid/weldinspector")

    # 安装程序 / 卸载程序的图标。
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/weld_inspector.ico")
        set(CPACK_NSIS_MUI_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/weld_inspector.ico")
        set(CPACK_NSIS_MUI_UNIICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/weld_inspector.ico")
    endif()

    set(CPACK_PACKAGE_FILE_NAME "WeldInspector-${PROJECT_VERSION}-win64")
else()
    # Linux：绿色 tar.gz。
    set(CPACK_GENERATOR "TGZ")
    # 归档内路径相对化：解压后直接是 bin/ lib/ share/，而非 usr/local/...
    set(CPACK_PACKAGING_INSTALL_PREFIX "/")
    # 打包时 strip 一遍，去掉符号表。
    set(CPACK_STRIP_FILES ON)
    string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _weld_arch)
    set(CPACK_PACKAGE_FILE_NAME "WeldInspector-${PROJECT_VERSION}-linux-${_weld_arch}")
endif()

include(CPack)
