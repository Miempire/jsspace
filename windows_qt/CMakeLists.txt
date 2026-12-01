cmake_minimum_required(VERSION 3.21)

project(JSSpaceClient VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

if(MSVC)
    # 源码含中文，统一按 UTF-8 编译，避免乱码。
    add_compile_options(/utf-8 /MP)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets WebEngineWidgets)

qt_standard_project_setup()

qt_add_executable(JSSpaceClient WIN32
    src/main.cpp
    src/main_window.h
    src/main_window.cpp
)

target_link_libraries(JSSpaceClient PRIVATE
    Qt6::Widgets
    Qt6::WebEngineWidgets
)

set_target_properties(JSSpaceClient PROPERTIES
    OUTPUT_NAME "JSSpace"
    WIN32_EXECUTABLE ON
)
