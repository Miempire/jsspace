cmake_minimum_required(VERSION 3.21)

project(JSSpaceClient VERSION 1.7.17 LANGUAGES CXX)

# CEF 158 的公开头文件使用了 C++20 的 concepts/requires，必须按 C++20 编译。
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

if(MSVC)
    # 源码含中文，统一按 UTF-8 编译，避免乱码。
    add_compile_options(/utf-8 /MP)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Multimedia MultimediaWidgets Network OpenGL OpenGLWidgets Concurrent)

qt_standard_project_setup()

# ---------------------------------------------------------------- CEF
# CEF SDK 由 CI 下载并解压到 windows_qt/cef-sdk（含 include/ Release/ Resources/）。
set(CEF_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/cef-sdk" CACHE PATH "CEF SDK 根目录")
if(NOT EXISTS "${CEF_ROOT}/cmake/FindCEF.cmake")
    message(FATAL_ERROR "未找到 CEF SDK：${CEF_ROOT}（请先下载 CEF 二进制包并解压到该目录）")
endif()
list(APPEND CMAKE_MODULE_PATH "${CEF_ROOT}/cmake")
find_package(CEF REQUIRED)
add_subdirectory("${CEF_LIBCEF_DLL_WRAPPER_PATH}" libcef_dll_wrapper)
# CEF 包装库不含 Qt 代码，关闭自动 moc/uic/rcc，避免扫描上千个 CEF 头文件。
set_target_properties(libcef_dll_wrapper PROPERTIES
    AUTOMOC OFF
    AUTOUIC OFF
    AUTORCC OFF
)
# CEF 官方包装库默认用静态 CRT（/MT），而 Qt 客户端是动态 CRT（/MD）。
# 两者混用会在链接 JSSpace.exe 时报 LNK2038/LNK2005，这里强制统一成 /MD。
if(MSVC)
    set_target_properties(libcef_dll_wrapper PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    get_target_property(_jsspace_wrapper_opts libcef_dll_wrapper COMPILE_OPTIONS)
    if(_jsspace_wrapper_opts)
        list(TRANSFORM _jsspace_wrapper_opts REPLACE "^[-/]MTd?$" "/MD")
        set_target_properties(libcef_dll_wrapper PROPERTIES
            COMPILE_OPTIONS "${_jsspace_wrapper_opts}")
    endif()
    get_target_property(_jsspace_wrapper_flags libcef_dll_wrapper COMPILE_FLAGS)
    if(_jsspace_wrapper_flags)
        string(REGEX REPLACE "[-/]MTd?" "/MD" _jsspace_wrapper_flags "${_jsspace_wrapper_flags}")
        set_target_properties(libcef_dll_wrapper PROPERTIES
            COMPILE_FLAGS "${_jsspace_wrapper_flags}")
    endif()
    # 官方包的 CMake 脚本把 /MT 写在编译选项里，目录级选项会盖过目标属性，
    # 这里在目标级再追加 /MD；命令行上后出现的运行时选项生效。
    target_compile_options(libcef_dll_wrapper PRIVATE
        "$<$<CONFIG:Debug>:/MDd>"
        "$<$<NOT:$<CONFIG:Debug>>:/MD>")
endif()

set(APP_SOURCES
    src/main.cpp
    src/main_window.h
    src/main_window.cpp
    src/miniapp_dialog.h
    src/miniapp_dialog.cpp
    src/miniapp_policy.h
    src/cef_app.h
    src/cef_app.cpp
    src/cef_view.h
    src/cef_view.cpp
    src/crash_handler.h
    src/crash_handler.cpp
    src/media_session.h
    src/media_session.cpp
    src/notifier.h
    src/notifier.cpp
    src/settings_dialog.h
    src/settings_dialog.cpp
    src/custom_window.h
    src/custom_window.cpp
    src/pet_window.h
    src/pet_window.cpp
    src/asset_service.h
    src/asset_service.cpp
    src/shell_integration.h
    src/shell_integration.cpp
    src/updater.h
    src/updater.cpp
    src/tools.h
    src/tools.cpp
    src/video_player.h
    src/video_player.cpp
    src/local_music_dialog.h
    src/local_music_dialog.cpp
    src/resumable_download.h
    src/resumable_download.cpp
    # ---- 本机 AI 分轨（人声 / 伴奏）----
    src/stem/stem_dsp.h
    src/stem/stem_dsp.cpp
    src/stem/stem_separator.h
    src/stem/stem_separator.cpp
    src/stem/stem_audio.h
    src/stem/stem_audio.cpp
    src/stem/stem_dialog.h
    src/stem/stem_dialog.cpp
    src/mdk_video_widget.h
    src/mdk_video_widget.cpp
    # ---- 代理（Xray 内核 / 系统代理 / 订阅 / 设置界面）----
    src/proxy/proxy_node.h
    src/proxy/proxy_node.cpp
    src/proxy/proxy_link.h
    src/proxy/proxy_link.cpp
    src/proxy/xray_core.h
    src/proxy/xray_core.cpp
    src/proxy/xray_log.h
    src/proxy/xray_log.cpp
    src/proxy/xray_updater.h
    src/proxy/xray_updater.cpp
    src/proxy/system_proxy.h
    src/proxy/system_proxy.cpp
    src/proxy/proxy_store.h
    src/proxy/proxy_store.cpp
    src/proxy/subscription_fetcher.h
    src/proxy/subscription_fetcher.cpp
    src/proxy/proxy_service.h
    src/proxy/proxy_service.cpp
    src/proxy/proxy_ui.h
    src/proxy/proxy_ui.cpp
    src/proxy/server_edit_dialog.h
    src/proxy/server_edit_dialog.cpp
    src/proxy/proxy_settings_dialog.h
    src/proxy/proxy_settings_dialog.cpp
    src/proxy/jsl_tunnel.h
    src/proxy/jsl_tunnel.cpp
)

if(WIN32)
    # 图标由 CI 生成，存在时嵌入可执行文件。
    set(APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/app.ico")
    if(EXISTS "${APP_ICON}")
        set(APP_RC "${CMAKE_CURRENT_BINARY_DIR}/app.rc")
        file(WRITE "${APP_RC}" "IDI_ICON1 ICON \"${APP_ICON}\"\n")
        list(APPEND APP_SOURCES "${APP_RC}")
    endif()

    # 版本资源：文件说明、产品版本与版权，语言固定为英语（美国）。
    set(APP_VERSION_RC "${CMAKE_CURRENT_BINARY_DIR}/version.rc")
    file(WRITE "${APP_VERSION_RC}" [=[
#include <windows.h>

LANGUAGE LANG_ENGLISH, SUBLANG_ENGLISH_US

VS_VERSION_INFO VERSIONINFO
 FILEVERSION 1,6,40,0
 PRODUCTVERSION 1,6,40,0
 FILEFLAGSMASK 0x3fL
 FILEFLAGS 0x0L
 FILEOS VOS_NT_WINDOWS32
 FILETYPE VFT_APP
 FILESUBTYPE 0x0L
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904B0"
        BEGIN
            VALUE "CompanyName", "Mi Empire"
            VALUE "FileDescription", "Jsspace"
            VALUE "FileVersion", "1.7.17"
            VALUE "InternalName", "JSSpace"
            VALUE "LegalCopyright", "Copyright (C) 2022-2026 MI Empire.All Rights Reserved by Mi Empire."
            VALUE "OriginalFilename", "JSSpace.exe"
            VALUE "ProductName", "Jsspace"
            VALUE "ProductVersion", "1.7.17"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x409, 1200
    END
END
]=])
    list(APPEND APP_SOURCES "${APP_VERSION_RC}")
endif()

# ---------------------------------------------------------------- Live2D
# Cubism Native SDK 与 GLEW 由 CI 下载到 windows_qt/cubism-sdk、windows_qt/glew-sdk。
# 两者都带有专有/第三方二进制，不进入仓库；缺失时自动关闭 Live2D 桌宠功能。
set(JSSPACE_LIVE2D_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/cubism-sdk")
set(JSSPACE_GLEW_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/glew-sdk")
set(JSSPACE_LIVE2D OFF)
if(WIN32
   AND EXISTS "${JSSPACE_LIVE2D_ROOT}/Framework/CMakeLists.txt"
   AND EXISTS "${JSSPACE_LIVE2D_ROOT}/Core/include/Live2DCubismCore.h"
   AND EXISTS "${JSSPACE_GLEW_ROOT}/include/GL/glew.h")
    if(MSVC_VERSION GREATER_EQUAL 1930)
        set(_jsspace_core_compiler 143)
    elseif(MSVC_VERSION GREATER_EQUAL 1920)
        set(_jsspace_core_compiler 142)
    else()
        set(_jsspace_core_compiler 141)
    endif()
    # 客户端使用 /MD，这里链接同运行库的静态 Core，避免额外分发 DLL。
    set(_jsspace_core_lib
        "${JSSPACE_LIVE2D_ROOT}/Core/lib/windows/x86_64/${_jsspace_core_compiler}/Live2DCubismCore_MD.lib")
    file(GLOB _jsspace_glew_libs
        "${JSSPACE_GLEW_ROOT}/lib/Release/x64/glew32s.lib"
        "${JSSPACE_GLEW_ROOT}/lib/x64/glew32s.lib")
    if(NOT _jsspace_glew_libs)
        # 官方压缩包偶尔会换一层目录，兜底再找一次。
        file(GLOB_RECURSE _jsspace_glew_libs "${JSSPACE_GLEW_ROOT}/lib/*/glew32s.lib")
    endif()
    if(EXISTS "${_jsspace_core_lib}" AND _jsspace_glew_libs)
        list(GET _jsspace_glew_libs 0 _jsspace_glew_lib)
        message(STATUS "启用 Live2D 引擎：${JSSPACE_LIVE2D_ROOT}")

        add_library(Live2DCubismCore STATIC IMPORTED)
        set_target_properties(Live2DCubismCore PROPERTIES
            IMPORTED_LOCATION "${_jsspace_core_lib}"
            INTERFACE_INCLUDE_DIRECTORIES "${JSSPACE_LIVE2D_ROOT}/Core/include")

        # Cubism 官方 CMake 依赖这些变量来挑选渲染后端。
        set(FRAMEWORK_SOURCE OpenGL)
        add_subdirectory("${JSSPACE_LIVE2D_ROOT}/Framework"
                         "${CMAKE_CURRENT_BINARY_DIR}/cubism-framework")
        set_target_properties(Framework PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
        target_compile_definitions(Framework PUBLIC CSM_TARGET_WIN_GL GLEW_STATIC)
        target_compile_definitions(Framework PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_include_directories(Framework PUBLIC "${JSSPACE_GLEW_ROOT}/include")
        target_link_libraries(Framework PUBLIC Live2DCubismCore "${_jsspace_glew_lib}")

        list(APPEND APP_SOURCES
            src/live2d/live2d_engine.h
            src/live2d/live2d_engine.cpp
            src/live2d/live2d_window.h
            src/live2d/live2d_window.cpp
            src/live2d/lpk_import.h
            src/live2d/lpk_import.cpp
            src/live2d/live2d_preview_dialog.h
            src/live2d/live2d_preview_dialog.cpp)
        set(JSSPACE_LIVE2D ON)
    else()
        message(WARNING "找到 Cubism SDK 但缺少 Core 库或 GLEW，Live2D 桌宠将被禁用")
    endif()
endif()

qt_add_executable(JSSpaceClient WIN32
    ${APP_SOURCES}
)

target_link_libraries(JSSpaceClient PRIVATE
    Qt6::Widgets
    Qt6::Multimedia
    Qt6::MultimediaWidgets
    Qt6::Network
    Qt6::OpenGL
    Qt6::OpenGLWidgets
    Qt6::Concurrent
)

if(WIN32)
    # ---------------------------------------------------------- 右键菜单扩展
    # Windows 11 新版一级菜单的 IExplorerCommand 实现（不依赖 Qt）。
    # 用静态 CRT，避免在资源管理器进程里加载时缺少运行库。
    add_library(JSSpaceShell SHARED shell/jsspace_shell.cpp shell/JSSpaceShell.def)
    target_compile_definitions(JSSpaceShell PRIVATE NOMINMAX UNICODE _UNICODE)
    target_link_libraries(JSSpaceShell PRIVATE ole32 oleaut32 uuid shell32 shlwapi advapi32 user32)
    set_target_properties(JSSpaceShell PROPERTIES
        OUTPUT_NAME JSSpaceShell
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
    add_custom_command(TARGET JSSpaceShell POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:JSSpaceShell>" "$<TARGET_FILE_DIR:JSSpaceClient>"
        COMMENT "复制右键菜单扩展"
        VERBATIM)

    # 深色标题栏
    target_link_libraries(JSSpaceClient PRIVATE dwmapi)
    # 系统代理需要 WinINET 的 InternetSetOption 刷新浏览器设置
    target_link_libraries(JSSpaceClient PRIVATE wininet)
    # 资源管理器右键菜单（注册表 / SHChangeNotify / SHDeleteKey）
    target_link_libraries(JSSpaceClient PRIVATE advapi32 shlwapi shell32)
    # MP3 导出使用 Media Foundation 编码器
    target_link_libraries(JSSpaceClient PRIVATE mfplat mfreadwrite mfuuid ole32)

    # ---------------------------------------------------------- CEF 内核
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(_jsspace_cef_lib "${CEF_LIB_DEBUG}")
    else()
        set(_jsspace_cef_lib "${CEF_LIB_RELEASE}")
    endif()
    if(NOT _jsspace_cef_lib)
        set(_jsspace_cef_lib "${CEF_ROOT}/Release/libcef.lib")
    endif()
    target_include_directories(JSSpaceClient PRIVATE "${CEF_ROOT}")
    target_link_libraries(JSSpaceClient PRIVATE
        "${_jsspace_cef_lib}"
        libcef_dll_wrapper
        ${CEF_STANDARD_LIBS}
    )

    # CEF 运行库（libcef.dll / chrome_elf.dll / v8 快照等）随程序分发。
    file(GLOB _jsspace_cef_runtime
        "${CEF_ROOT}/Release/*.dll"
        "${CEF_ROOT}/Release/*.bin"
        "${CEF_ROOT}/Release/*.json")
    foreach(_file IN LISTS _jsspace_cef_runtime)
        add_custom_command(TARGET JSSpaceClient POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_file}" "$<TARGET_FILE_DIR:JSSpaceClient>"
            COMMENT "复制 CEF 运行库"
            VERBATIM)
    endforeach()
    # 资源包（*.pak / icudtl.dat / locales）需要复制到可执行文件目录。
    add_custom_command(TARGET JSSpaceClient POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CEF_ROOT}/Resources" "$<TARGET_FILE_DIR:JSSpaceClient>"
        COMMENT "复制 CEF 资源文件"
        VERBATIM)

    # ---------------------------------------------------------- Xray 内核
    # 两套内核随包分发，运行时按系统原生架构挑一个（见 XrayCore::targetArchitecture）。
    set(JSSPACE_XRAY_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../XrayCores")
    set(JSSPACE_XRAY_FILES xray.exe geoip.dat geosite.dat wintun.dll)
    foreach(_pair "x64=Xray-windows-64" "arm64=Xray-windows-arm64-v8a")
        string(REPLACE "=" ";" _parts "${_pair}")
        list(GET _parts 0 _arch)
        list(GET _parts 1 _dir)
        set(_xray_src "${JSSPACE_XRAY_ROOT}/${_dir}")
        if(EXISTS "${_xray_src}/xray.exe")
            message(STATUS "打包 Xray 内核（${_arch}）：${_xray_src}")
            add_custom_command(TARGET JSSpaceClient POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory
                        "$<TARGET_FILE_DIR:JSSpaceClient>/xray/${_arch}")
            foreach(_file IN LISTS JSSPACE_XRAY_FILES)
                if(EXISTS "${_xray_src}/${_file}")
                    add_custom_command(TARGET JSSpaceClient POST_BUILD
                        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                                "${_xray_src}/${_file}"
                                "$<TARGET_FILE_DIR:JSSpaceClient>/xray/${_arch}/${_file}"
                        COMMENT "复制内核文件 ${_arch}/${_file}")
                endif()
            endforeach()
        else()
            message(WARNING "未找到 Xray 内核：${_xray_src}（${_arch} 架构的代理功能不可用）")
        endif()
    endforeach()

    # ---------------------------------------------------------- MDK 视频内核
    # mdk-sdk 压缩包解压到 windows_qt/mdk-sdk（可能自带一层版本目录）。
    set(JSSPACE_MDK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/mdk-sdk" CACHE PATH "mdk-sdk 根目录")
    file(GLOB _mdk_player_headers
        "${JSSPACE_MDK_ROOT}/include/mdk/Player.h"
        "${JSSPACE_MDK_ROOT}/*/include/mdk/Player.h")
    if(_mdk_player_headers)
        list(GET _mdk_player_headers 0 _mdk_player_header)
        get_filename_component(_mdk_include_dir "${_mdk_player_header}" DIRECTORY)
        get_filename_component(_mdk_include_dir "${_mdk_include_dir}" DIRECTORY)
        get_filename_component(_mdk_root "${_mdk_include_dir}" DIRECTORY)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64")
            set(_mdk_arch arm64)
        else()
            set(_mdk_arch x64)
        endif()
        file(GLOB _mdk_libs
            "${_mdk_root}/lib/${_mdk_arch}/mdk.lib"
            "${_mdk_root}/lib/mdk.lib"
            "${_mdk_root}/lib/${_mdk_arch}/libmdk.a")
        if(NOT _mdk_libs)
            # 不同版本的 SDK 包目录名不同，兜底再找一层。
            file(GLOB _mdk_libs "${_mdk_root}/lib/*/mdk.lib")
        endif()
        file(GLOB _mdk_dlls
            "${_mdk_root}/bin/${_mdk_arch}/*.dll"
            "${_mdk_root}/bin/*.dll")
        if(_mdk_libs)
            message(STATUS "启用 MDK 视频内核（${_mdk_arch}）：${_mdk_root}")
            target_include_directories(JSSpaceClient PRIVATE "${_mdk_include_dir}")
            target_link_libraries(JSSpaceClient PRIVATE ${_mdk_libs})
            target_compile_definitions(JSSpaceClient PRIVATE JSSPACE_HAS_MDK=1)
            foreach(_dll IN LISTS _mdk_dlls)
                get_filename_component(_dll_name "${_dll}" NAME)
                add_custom_command(TARGET JSSpaceClient POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                            "${_dll}" "$<TARGET_FILE_DIR:JSSpaceClient>/${_dll_name}"
                    COMMENT "复制 MDK 运行库 ${_dll_name}")
            endforeach()
        else()
            message(WARNING "找到 MDK 头文件但缺少库文件，视频回退到 Qt Multimedia")
        endif()
    else()
        message(WARNING "未找到 mdk-sdk，视频回退到 Qt Multimedia")
    endif()

    # ---------------------------------------------------------- 本机 AI 分轨
    # ONNX Runtime SDK 由 CI 解压到 windows_qt/onnxruntime-sdk（include/ + lib/）。
    set(JSSPACE_ORT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/onnxruntime-sdk"
        CACHE PATH "ONNX Runtime SDK 根目录")
    file(GLOB _ort_headers "${JSSPACE_ORT_ROOT}/include/onnxruntime_cxx_api.h")
    file(GLOB_RECURSE _ort_dlls "${JSSPACE_ORT_ROOT}/*.dll")
    if(_ort_headers AND _ort_dlls)
        message(STATUS "启用本机 AI 分轨：${JSSPACE_ORT_ROOT}")
        target_include_directories(JSSpaceClient PRIVATE "${JSSPACE_ORT_ROOT}/include")
        target_compile_definitions(JSSpaceClient PRIVATE JSSPACE_HAS_ORT=1)
        foreach(_dll IN LISTS _ort_dlls)
            get_filename_component(_dll_name "${_dll}" NAME)
            add_custom_command(TARGET JSSpaceClient POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${_dll}" "$<TARGET_FILE_DIR:JSSpaceClient>/${_dll_name}"
                COMMENT "复制 ONNX Runtime 运行库 ${_dll_name}")
        endforeach()
    else()
        message(WARNING "未找到 onnxruntime-sdk，本机 AI 分轨将被禁用")
    endif()

    # 分轨模型随安装包分发（CI 下载到 windows_qt/models）。
    file(GLOB _stem_models "${CMAKE_CURRENT_SOURCE_DIR}/models/*.onnx")
    if(_stem_models)
        add_custom_command(TARGET JSSpaceClient POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                    "$<TARGET_FILE_DIR:JSSpaceClient>/models"
            COMMENT "复制分轨模型")
        foreach(_model IN LISTS _stem_models)
            add_custom_command(TARGET JSSpaceClient POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${_model}" "$<TARGET_FILE_DIR:JSSpaceClient>/models")
        endforeach()
    endif()

    # ---------------------------------------------------------- Live2D 运行库
    if(JSSPACE_LIVE2D)
        target_link_libraries(JSSpaceClient PRIVATE Framework opengl32)
        target_compile_definitions(JSSpaceClient PRIVATE JSSPACE_HAS_LIVE2D=1 GLEW_STATIC)
        target_include_directories(JSSpaceClient PRIVATE "${JSSPACE_GLEW_ROOT}/include")
        # Cubism 渲染器在运行时从 FrameworkShaders 目录读取着色器（路径相对工作目录）。
        add_custom_command(TARGET JSSpaceClient POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${JSSPACE_LIVE2D_ROOT}/Framework/src/Rendering/OpenGL/Shaders/Standard"
                    "$<TARGET_FILE_DIR:JSSpaceClient>/FrameworkShaders"
            COMMENT "复制 Live2D 着色器"
            VERBATIM)
        # 内置示例模型（Haru）随包分发，页面可用 model: "Haru" 直接创建。
        add_custom_command(TARGET JSSpaceClient POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${JSSPACE_LIVE2D_ROOT}/Samples/Resources/Haru"
                    "$<TARGET_FILE_DIR:JSSpaceClient>/live2d/Haru"
            COMMENT "复制 Live2D 示例模型"
            VERBATIM)
    endif()

    # 系统媒体控制（SMTC）依赖 Windows SDK 的 ABI/WRL 头文件。
    set(_smtc_sdk "")
    foreach(_root "$ENV{WindowsSdkDir}" "C:/Program Files (x86)/Windows Kits/10")
        if(_root AND EXISTS "${_root}/Include")
            file(GLOB _sdk_versions LIST_DIRECTORIES true "${_root}/Include/*")
            list(SORT _sdk_versions)
            list(REVERSE _sdk_versions)
            foreach(_ver IN LISTS _sdk_versions)
                if(EXISTS "${_ver}/winrt/windows.media.h"
                   AND EXISTS "${_ver}/um/systemmediatransportcontrolsinterop.h")
                    set(_smtc_sdk "${_ver}")
                    break()
                endif()
            endforeach()
        endif()
        if(_smtc_sdk)
            break()
        endif()
    endforeach()
    if(_smtc_sdk)
        message(STATUS "启用 Windows 系统媒体控制 (SMTC): ${_smtc_sdk}")
        target_include_directories(JSSpaceClient PRIVATE "${_smtc_sdk}/winrt"
                                                         "${_smtc_sdk}/um")
        target_compile_definitions(JSSpaceClient PRIVATE JSSPACE_HAS_SMTC=1)
        target_link_libraries(JSSpaceClient PRIVATE WindowsApp)
    else()
        message(WARNING "未找到 Windows SDK 媒体控制头文件，SMTC 功能将被禁用")
    endif()
endif()

set_target_properties(JSSpaceClient PROPERTIES
    OUTPUT_NAME "JSSpace"
    WIN32_EXECUTABLE ON
)
