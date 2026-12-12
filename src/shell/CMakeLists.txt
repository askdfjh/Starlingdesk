cmake_minimum_required(VERSION 3.24)
project(RemoteDeskShell LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Network)

# WIN32：GUI 子系统（-mwindows），双击运行不弹控制台黑框
add_executable(remotedesk WIN32
    main.cpp
    MainWindow.cpp
    MainWindow.h
    Tailnet.cpp
    Tailnet.h
    Pairing.cpp
    Pairing.h
    SunshineHost.cpp
    SunshineHost.h
)

target_link_libraries(remotedesk PRIVATE Qt6::Widgets Qt6::Network)

if(WIN32)
    # 图标与清单随 exe 走，资源管理器里显示正常图标
    set(RD_RC "${CMAKE_SOURCE_DIR}/packaging/windows/app.rc")
    target_sources(remotedesk PRIVATE ${RD_RC})
    set_source_files_properties(${RD_RC} PROPERTIES
        OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/packaging/windows/remotedesk.ico")
endif()

