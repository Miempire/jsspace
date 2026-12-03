cmake_minimum_required(VERSION 3.21)

project(JSSpaceClient VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

if(MSVC)
    # 源码含中文，统一按 UTF-8 编译，避免乱码。
    add_compile_options(/utf-8 /MP)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets WebEngineWidgets Multimedia MultimediaWidgets Network)

qt_standard_project_setup()

set(APP_SOURCES
    src/main.cpp
    src/main_window.h
    src/main_window.cpp
    src/media_session.h
    src/media_session.cpp
    src/notifier.h
    src/notifier.cpp
    src/tools.h
    src/tools.cpp
    src/video_player.h
    src/video_player.cpp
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
 FILEVERSION 1,1,0,12
 PRODUCTVERSION 1,1,0,12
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
            VALUE "FileVersion", "1.1.0.12"
            VALUE "InternalName", "JSSpace"
            VALUE "LegalCopyright", "Copyright (C) 2022-2026 MI Empire.All Rights Reserved by Mi Empire."
            VALUE "OriginalFilename", "JSSpace.exe"
            VALUE "ProductName", "Jsspace"
            VALUE "ProductVersion", "1.1.0.12"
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

qt_add_executable(JSSpaceClient WIN32
    ${APP_SOURCES}
)

target_link_libraries(JSSpaceClient PRIVATE
    Qt6::Widgets
    Qt6::WebEngineWidgets
    Qt6::Multimedia
    Qt6::MultimediaWidgets
    Qt6::Network
)

if(WIN32)
    # 深色标题栏
    target_link_libraries(JSSpaceClient PRIVATE dwmapi)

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
