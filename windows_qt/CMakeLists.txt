cmake_minimum_required(VERSION 3.21)

project(JSSpaceClient VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

if(MSVC)
    # 源码含中文，统一按 UTF-8 编译，避免乱码。
    add_compile_options(/utf-8 /MP)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets WebEngineWidgets Multimedia MultimediaWidgets)

qt_standard_project_setup()

set(APP_SOURCES
    src/main.cpp
    src/main_window.h
    src/main_window.cpp
    src/notifier.h
    src/notifier.cpp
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
endif()

qt_add_executable(JSSpaceClient WIN32
    ${APP_SOURCES}
)

target_link_libraries(JSSpaceClient PRIVATE
    Qt6::Widgets
    Qt6::WebEngineWidgets
    Qt6::Multimedia
    Qt6::MultimediaWidgets
)

if(WIN32)
    # 深色标题栏
    target_link_libraries(JSSpaceClient PRIVATE dwmapi)
endif()

set_target_properties(JSSpaceClient PROPERTIES
    OUTPUT_NAME "JSSpace"
    WIN32_EXECUTABLE ON
)
