# WeldDependencies —— 找齐第三方依赖。
#
# 分三类处理：
#   1. Qt6 / SQLite / nlohmann —— 本机必有，find_package 即可。
#   2. libtiff               —— 可选，缺失时 TIFF 走 Qt 解码回退。
#   3. ONNX Runtime / GDCM   —— 推理与 DICOM 解码，缺失时由自检明确报出。
#
# 命名约定（CMake 只允许 IMPORTED / ALIAS 目标带 "::"）：
#   WELD_<NAME>       —— 真实的 IMPORTED 目标，指向实际库。
#   WELD::<NAME>       —— INTERFACE IMPORTED 转发目标，供本项目 target_link_libraries。
#
# 关键依赖缺失时统一走 WELD_REQUIRED()：把安装命令打到 stderr 并退出，
# 避免编出一个「看着能跑、其实跑不了」的二进制。

include_guard(GLOBAL)

# WELD_REQUIRED(<布尔变量> <名字> <状态> <安装提示>)
function(WELD_REQUIRED found name status hint)
    if(NOT ${found})
        message(FATAL_ERROR
            "\n"
            "缺少依赖：${name}\n"
            "  ${status}\n"
            "\n"
            "安装方式：\n"
            "${hint}\n")
    endif()
endfunction()

# ---------------------------------------------------------------------------
# Qt6
# ---------------------------------------------------------------------------
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network)

# ---------------------------------------------------------------------------
# SQLite3
# ---------------------------------------------------------------------------
find_package(SQLite3 QUIET)
if(NOT SQLite3_FOUND)
    message(STATUS "系统未提供 SQLite3 CMake 包，改用手工查找")
    find_path(SQLite3_INCLUDE_DIRS NAMES sqlite3.h)
    find_library(SQLite3_LIBRARIES NAMES sqlite3)
    if(SQLite3_INCLUDE_DIRS AND SQLite3_LIBRARIES)
        set(SQLite3_FOUND TRUE)
    endif()
endif()

if(SQLite3_FOUND)
    # CMake 3.14+ 官方包用 SQLite3::SQLite3；老版本用 SQLite::SQLite3。
    # 两条都要认，只为了屏蔽 FindSQLite3 的版本差异。
    if(TARGET SQLite3::SQLite3)
        set(SQLITE_TARGET SQLite3::SQLite3)
    elseif(TARGET SQLite::SQLite3)
        set(SQLITE_TARGET SQLite::SQLite3)
    endif()

    if(SQLITE_TARGET)
        add_library(WELD_SQLite INTERFACE IMPORTED)
        set_property(TARGET WELD_SQLite PROPERTY INTERFACE_LINK_LIBRARIES ${SQLITE_TARGET})
    else()
        add_library(WELD_SQLite UNKNOWN IMPORTED)
        set_target_properties(WELD_SQLite PROPERTIES IMPORTED_LOCATION "${SQLite3_LIBRARIES}" INTERFACE_INCLUDE_DIRECTORIES "${SQLite3_INCLUDE_DIRS}")
    endif()
    add_library(WELD::SQLite INTERFACE IMPORTED)
    set_property(TARGET WELD::SQLite PROPERTY INTERFACE_LINK_LIBRARIES WELD_SQLite)
endif()
WELD_REQUIRED(SQLite3_FOUND "SQLite3" "系统未提供 SQLite3 开发包"
    "  Arch:    sudo pacman -S sqlite\n  Debian:  sudo apt install libsqlite3-dev")

# ---------------------------------------------------------------------------
# nlohmann/json
# ---------------------------------------------------------------------------
find_package(nlohmann_json 3.11 QUIET)
if(NOT nlohmann_json_FOUND)
    find_path(NLOHMANN_JSON_INCLUDE_DIR nlohmann/json.hpp)
    if(NLOHMANN_JSON_INCLUDE_DIR)
        add_library(nlohmann_json INTERFACE)
        target_include_directories(nlohmann_json INTERFACE ${NLOHMANN_JSON_INCLUDE_DIR})
        add_library(nlohmann_json::nlohmann_json ALIAS nlohmann_json)
        set(nlohmann_json_FOUND TRUE)
    endif()
endif()
WELD_REQUIRED(nlohmann_json_FOUND "nlohmann/json" "本机未找到 nlohmann/json 头文件"
    "  Arch:    sudo pacman -S nlohmann-json\n  Debian:  sudo apt install nlohmann-json3-dev")

# ---------------------------------------------------------------------------
# libtiff（可选）：缺失时 TIFF 走 Qt imageformats 插件回退。
# ---------------------------------------------------------------------------
find_package(TIFF QUIET)

set(WELD_HAVE_TIFF 0)
if(TIFF_FOUND)
    add_library(WELD_TIFF INTERFACE IMPORTED)
    set_property(TARGET WELD_TIFF PROPERTY INTERFACE_LINK_LIBRARIES TIFF::TIFF)
    set(WELD_HAVE_TIFF 1)
    set(WELD_TIFF_STATUS "found (${TIFF_VERSION_STRING})")
else()
    add_library(WELD_TIFF INTERFACE IMPORTED)
    set(WELD_TIFF_STATUS "缺失 —— TIFF 回退到 Qt 解码器")
endif()
add_library(WELD::TIFF INTERFACE IMPORTED)
set_property(TARGET WELD::TIFF PROPERTY INTERFACE_LINK_LIBRARIES WELD_TIFF)

# ---------------------------------------------------------------------------
# GDCM（DICOM 解码，内置 JPEG / JPEG-LS / JPEG2000 / RLE）
#
# pacman 的 gdcm 包**不装** CMake config，所以 find_package 之后还要手工
# 找头文件与库；两种来源都覆盖。
#
# 不是硬性中断条件：缺失时程序照常编译运行，只是解不了 .dcm，
# 由 --selftest 的「压缩 DICOM 解码」项明确报出来。
# ---------------------------------------------------------------------------
find_package(GDCM QUIET CONFIG)

# ⚠️ 有些发行版的 gdcm 包会装一个**空的 / 不完整的** GDCMConfig.cmake：
#    find_package 报 GDCM_FOUND=1，但既没有 target 也没有库文件。
#    直接信这个标志会编出「include 不到 gdcmDataSet.h」的产物。
#    所以一律以「头文件 + 库都真的找到」为准，config 包只用来取 include 路径。
# ⚠️ 头文件目录名带版本号，且**不能只写死 gdcm-3.0**：Arch 的 gdcm 3.2 装在
#    /usr/include/gdcm-3.2，Debian/UOS 是 /usr/include/gdcm-3.0。只搜 3.0 会
#    静默漏掉（库能找到、就是没头文件），编出来的程序解不了 .dcm 却在自检里
#    显示「未启用 GDCM」，很容易被误判成没装。
#    这里扫 glob 取 basename，而不是继续追加版本号 —— 上游随时可能出 gdcm-3.3。
set(_weld_gdcm_path_suffixes gdcm gdcm-3.0)
file(GLOB _weld_gdcm_dirs LIST_DIRECTORIES true
     "/usr/include/gdcm*"
     "/usr/local/include/gdcm*"
     "/opt/local/include/gdcm*")
foreach(_dir IN LISTS _weld_gdcm_dirs)
    if(IS_DIRECTORY "${_dir}")
        get_filename_component(_leaf "${_dir}" NAME)
        list(APPEND _weld_gdcm_path_suffixes "${_leaf}")
    endif()
endforeach()
list(REMOVE_DUPLICATES _weld_gdcm_path_suffixes)

# 手工指定头文件目录（自编译 / 非标准前缀）：给了就直接用，不再搜。
#   cmake -S . -B build -DWELD_GDCM_INCLUDE_DIR=/opt/gdcm/include/gdcm-3.2
if(WELD_GDCM_INCLUDE_DIR AND EXISTS "${WELD_GDCM_INCLUDE_DIR}/gdcmImageReader.h")
    set(GDCM_INCLUDE_DIR "${WELD_GDCM_INCLUDE_DIR}")
    set(GDCM_INCLUDE_DIR "${GDCM_INCLUDE_DIR}" CACHE PATH "GDCM 头文件目录" FORCE)
endif()

# CMake 把「没找到」也缓存下来。不清掉的话，用户**装完依赖后重新 cmake 依然
# 找不到** —— README 里「装好直接重新 cmake 即可」这句话对头文件就是假的。
if(GDCM_INCLUDE_DIR MATCHES "-NOTFOUND$")
    unset(GDCM_INCLUDE_DIR CACHE)
endif()
if(NOT GDCM_INCLUDE_DIR)
    find_path(GDCM_INCLUDE_DIR NAMES gdcmImageReader.h
              PATH_SUFFIXES ${_weld_gdcm_path_suffixes})
endif()
find_library(GDCM_LIBRARY NAMES gdcmMSHQ gdcmCommon gdcmDataDict gdcmCodec)

# ⚠️ GDCM 3.x 把「一个 libgdcmMSHQ」拆成了一组共享库，链接时**必须整组都链**，
#    只链第一个找到的会在链接期报一批 undefined reference：
#      gdcm::ImageReader        → libgdcmMSFF.so
#      gdcm::PixelFormat::Get…  → libgdcmCommon.so（拆分后的新归属）
#      typeinfo for gdcm::Value → libgdcmDSED.so
#    2.x 只有一个 libgdcmMSHQ，所以下面按「找到就用」的方式兼容两代。
set(_weld_gdcm_lib_names gdcmMSHQ)
if(UNIX AND NOT APPLE)
    list(APPEND _weld_gdcm_lib_names
         gdcmMSFF gdcmDSED gdcmIOD gdcmMEXD gdcmcharls
         gdcmCommon gdcmDataDict gdcmDICT)
endif()

set(WELD_GDCM_LIBRARIES "")
foreach(_name IN LISTS _weld_gdcm_lib_names)
    find_library(WELD_GDCM_LIB_${_name} NAMES ${_name})
    if(WELD_GDCM_LIB_${_name})
        list(APPEND WELD_GDCM_LIBRARIES "${WELD_GDCM_LIB_${_name}}")
        mark_as_advanced(WELD_GDCM_LIB_${_name})
    endif()
endforeach()

set(WELD_GDCM_FOUND FALSE)
if(WIN32 AND TARGET gdcmMSFF)
    # 仅 Windows 走这条分支：vcpkg 的 GDCM 3.x CONFIG 包会提供一套 IMPORTED 目标
    # （注意**没有** GDCM:: 前缀），并且按配置区分 Release / Debug。优先用它：
    # 手工 find_library 在多配置生成器（VS）下会抓到 debug 库，和 Release 编译
    # 混用会报 LNK2038（RuntimeLibrary 不匹配）。
    #
    # ⚠️ 特意限定 WIN32：Linux 侧（含源码构建 GDCM 的打包链路）已用下方手工路径
    #    验证通过，行为保持不变；CONFIG 目标分支不在 Linux 生效。
    set(_weld_gdcm_targets gdcmMSFF gdcmMEXD gdcmIOD gdcmDSED gdcmDICT gdcmCommon gdcmcharls)
    set(_weld_gdcm_target_list "")
    foreach(_weld_gdcm_target IN LISTS _weld_gdcm_targets)
        if(TARGET ${_weld_gdcm_target})
            list(APPEND _weld_gdcm_target_list ${_weld_gdcm_target})
        endif()
    endforeach()
    add_library(WELD_GDCM_LIB INTERFACE IMPORTED)
    set_property(TARGET WELD_GDCM_LIB PROPERTY
                 INTERFACE_LINK_LIBRARIES "${_weld_gdcm_target_list}")
    set(WELD_GDCM_STATUS "found (config targets: ${_weld_gdcm_target_list})")
    set(WELD_GDCM_FOUND TRUE)
elseif(GDCM_INCLUDE_DIR AND WELD_GDCM_LIBRARIES)
    # 整组共享库：转成「裸路径列表」交给 imported target。
    add_library(WELD_GDCM_LIB INTERFACE IMPORTED)
    set_property(TARGET WELD_GDCM_LIB PROPERTY
                 INTERFACE_LINK_LIBRARIES "${WELD_GDCM_LIBRARIES}")
    set_property(TARGET WELD_GDCM_LIB PROPERTY
                 INTERFACE_INCLUDE_DIRECTORIES "${GDCM_INCLUDE_DIR}")
    list(LENGTH WELD_GDCM_LIBRARIES _weld_gdcm_count)
    set(WELD_GDCM_STATUS "found (${_weld_gdcm_count} 个库, ${GDCM_INCLUDE_DIR})")
    set(WELD_GDCM_FOUND TRUE)
elseif(GDCM_FOUND AND GDCM_LIBRARIES)
    # 只有 config 包可用的情况（例如官方预编译包）：走它给的库列表。
    add_library(WELD_GDCM_LIB INTERFACE IMPORTED)
    set_property(TARGET WELD_GDCM_LIB PROPERTY INTERFACE_LINK_LIBRARIES ${GDCM_LIBRARIES})
    set(WELD_GDCM_STATUS "found (config)")
    set(WELD_GDCM_FOUND TRUE)
endif()

set(WELD_HAVE_GDCM 0)
if(WELD_GDCM_FOUND)
    set(WELD_HAVE_GDCM 1)
endif()
add_library(WELD::GDCM INTERFACE IMPORTED)
if(TARGET WELD_GDCM_LIB)
    set_property(TARGET WELD::GDCM PROPERTY INTERFACE_LINK_LIBRARIES WELD_GDCM_LIB)
else()
    set_property(TARGET WELD::GDCM PROPERTY INTERFACE_LINK_LIBRARIES "")
endif()

if(NOT WELD_GDCM_FOUND)
    message(WARNING
        "未找到 GDCM —— .dcm 将无法解码（自检会报出来）。\n"
        "  Arch: sudo pacman -S gdcm | Debian: sudo apt install libgdcm-dev")
endif()

# ---------------------------------------------------------------------------
# ONNX Runtime C++
#
# 两种来源：
#   a. 已安装的开发包（pacman 的 onnxruntime-cpu 会带上头文件）；
#   b. 只放了运行时库（用 -DCMAKE_PREFIX_PATH=<解压目录> 指定）。
#
# 硬性要求：缺了就没法推理，不能降级。
#
# ⚠️ 顺序上**先手工找、find_package(CONFIG) 后做**：官方发布的
#    onnxruntime-linux-x64-*.tgz 里 onnxruntimeTargets.cmake 硬编码了
#    ${prefix}/lib64/libonnxruntime.so，而包里实际只有 lib/ —— 直接
#    find_package 会在 configure 阶段报「文件不存在」。
# ---------------------------------------------------------------------------
# 同上：装完 ORT 后重新 cmake 必须能重新找到，否则「装好直接重跑」这条指引是假的。
if(ORT_INCLUDE_DIR MATCHES "-NOTFOUND$")
    unset(ORT_INCLUDE_DIR CACHE)
endif()
find_path(ORT_INCLUDE_DIR NAMES onnxruntime_cxx_api.h)
find_library(ORT_LIBRARY NAMES onnxruntime onnxruntime.so.1.30.0 onnxruntime.so)

set(WELD_ORT_FOUND FALSE)
if(ORT_INCLUDE_DIR AND ORT_LIBRARY)
    add_library(WELD_ORT_LIB UNKNOWN IMPORTED)
    set_target_properties(WELD_ORT_LIB PROPERTIES IMPORTED_LOCATION "${ORT_LIBRARY}" INTERFACE_INCLUDE_DIRECTORIES "${ORT_INCLUDE_DIR}")
    set(WELD_ORT_STATUS "found (${ORT_LIBRARY})")
    set(WELD_ORT_FOUND TRUE)
else()
    # 手工查找失败（系统装在非标准位置）才退回官方 config 包。
    find_package(onnxruntime QUIET CONFIG)
    if(onnxruntime_FOUND)
        add_library(WELD_ORT_LIB INTERFACE IMPORTED)
        set_property(TARGET WELD_ORT_LIB PROPERTY
            INTERFACE_LINK_LIBRARIES onnxruntime::onnxruntime)
        set(WELD_ORT_STATUS "found (config)")
        set(WELD_ORT_FOUND TRUE)
    endif()
endif()

add_library(WELD::ONNXRUNTIME INTERFACE IMPORTED)
if(TARGET WELD_ORT_LIB)
    set_property(TARGET WELD::ONNXRUNTIME PROPERTY INTERFACE_LINK_LIBRARIES WELD_ORT_LIB)
else()
    set_property(TARGET WELD::ONNXRUNTIME PROPERTY INTERFACE_LINK_LIBRARIES "")
endif()
WELD_REQUIRED(WELD_ORT_FOUND "ONNX Runtime C++" "${WELD_ORT_STATUS}"
    "  Arch:    sudo pacman -S onnxruntime-cpu\n  Debian:  sudo apt install libonnxruntime-dev\n  或下载预编译包后用 -DCMAKE_PREFIX_PATH=<解压目录> 指定")

# ---------------------------------------------------------------------------
# 打包用：运行库搜索目录 + Windows 需要随包的 DLL。
# BundleRuntime.cmake 读这些变量，把非系统依赖收进包。
# ---------------------------------------------------------------------------
# ⚠️ 不要在这里先 `set(WELD_ORT_DLL "")`：CMake 4.x 的 find_file 看到同名变量
#    已定义（哪怕只是空串）就直接短路、根本不搜，于是永远找不到 DLL、永远打
#    那条「没找到 onnxruntime.dll」的假警告。默认值留到搜索之后再补。
if(WELD_ORT_FOUND AND ORT_LIBRARY)
    get_filename_component(WELD_ORT_LIB_DIR "${ORT_LIBRARY}" DIRECTORY)
    if(WIN32)
        # Windows 的 ORT_LIBRARY 指向 onnxruntime.lib（导入库），
        # 运行库 onnxruntime.dll 一般在同级目录。
        find_file(WELD_ORT_DLL NAMES onnxruntime.dll
                  HINTS "${WELD_ORT_LIB_DIR}" "${WELD_ORT_LIB_DIR}/../bin" NO_DEFAULT_PATH)
        if(NOT WELD_ORT_DLL)
            find_file(WELD_ORT_DLL NAMES onnxruntime.dll)
        endif()
        if(NOT WELD_ORT_DLL)
            message(WARNING "找到 ONNX Runtime 导入库但没找到 onnxruntime.dll —— "
                            "安装产物可能缺运行库，用 -DWELD_ORT_DLL=<路径> 指定")
        endif()
    endif()
endif()
if(NOT DEFINED WELD_ORT_DLL)
    set(WELD_ORT_DLL "")
endif()

set(WELD_RUNTIME_SEARCH_DIRS "")
if(DEFINED WELD_ORT_LIB_DIR)
    list(APPEND WELD_RUNTIME_SEARCH_DIRS "${WELD_ORT_LIB_DIR}")
endif()
foreach(_weld_dep_lib IN LISTS WELD_GDCM_LIBRARIES GDCM_LIBRARIES)
    if(_weld_dep_lib)
        get_filename_component(_weld_dep_dir "${_weld_dep_lib}" DIRECTORY)
        list(APPEND WELD_RUNTIME_SEARCH_DIRS "${_weld_dep_dir}")
    endif()
endforeach()
if(TIFF_FOUND AND TIFF_LIBRARY)
    get_filename_component(_weld_dep_dir "${TIFF_LIBRARY}" DIRECTORY)
    list(APPEND WELD_RUNTIME_SEARCH_DIRS "${_weld_dep_dir}")
endif()
if(WELD_RUNTIME_SEARCH_DIRS)
    list(REMOVE_DUPLICATES WELD_RUNTIME_SEARCH_DIRS)
endif()