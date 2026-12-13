cmake_minimum_required(VERSION 3.24)
project(StarlingdeskShell LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Network)

# WIN32：GUI 子系统（-mwindows），双击运行不弹控制台黑框
add_executable(starlingdesk WIN32
    main.cpp
    Icons.h
    MainWindow.cpp
    MainWindow.h
    Pages.cpp
    Pages.h
    ThemeManager.cpp
    ThemeManager.h
    ToggleSwitch.h
    Tailnet.cpp
    Tailnet.h
    Pairing.cpp
    Pairing.h
    SunshineHost.cpp
    SunshineHost.h
)

target_link_libraries(starlingdesk PRIVATE Qt6::Widgets Qt6::Network)

# 私有部署配置：构建时注入默认服务器地址，未提供则用代码内占位符
set(RD_LOGIN_SERVER "" CACHE STRING "默认控制面/账号服务地址")
if(RD_LOGIN_SERVER)
    target_compile_definitions(starlingdesk PRIVATE RD_DEFAULT_LOGIN_SERVER="${RD_LOGIN_SERVER}")
endif()

if(WIN32)
    # 原生标题栏深浅色（DwmSetWindowAttribute）
    target_link_libraries(starlingdesk PRIVATE dwmapi)
    # 图标与清单随 exe 走，资源管理器里显示正常图标
    set(RD_RC "${CMAKE_SOURCE_DIR}/packaging/windows/app.rc")
    target_sources(starlingdesk PRIVATE ${RD_RC})
    set_source_files_properties(${RD_RC} PROPERTIES
        OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/packaging/windows/starlingdesk.ico")
endif()

