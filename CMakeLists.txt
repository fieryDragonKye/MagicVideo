cmake_minimum_required(VERSION 3.21)

project(VideoMagic VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.11 REQUIRED COMPONENTS
    Core
    Gui
    Multimedia
    MultimediaWidgets
    Widgets
)

qt_standard_project_setup()

qt_add_executable(VideoMagic WIN32
    src/main.cpp
    src/player/VideoPlayerController.cpp
    src/player/VideoPlayerController.h
    src/ui/MainWindow.cpp
    src/ui/MainWindow.h
    resources/resources.qrc
)

target_include_directories(VideoMagic PRIVATE
    src
)

target_link_libraries(VideoMagic PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Multimedia
    Qt6::MultimediaWidgets
    Qt6::Widgets
)
