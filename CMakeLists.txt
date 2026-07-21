cmake_minimum_required(VERSION 3.21)

project(VideoMagic VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_AUTORCC ON)

option(VIDEOMAGIC_ENABLE_PLAYBACK_DIAGNOSTICS
    "Enable playback-only diagnostic entry points"
    OFF
)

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
    src/export/FrameExportService.cpp
    src/export/FrameExportService.h
    src/export/FrameSequenceExportService.cpp
    src/export/FrameSequenceExportService.h
    src/export/FrameSequenceVideoService.cpp
    src/export/FrameSequenceVideoService.h
    src/frame/FrameIndex.h
    src/frame/FrameIndexService.cpp
    src/frame/FrameIndexService.h
    src/media/MediaInfo.h
    src/media/MediaProbeService.cpp
    src/media/MediaProbeService.h
    src/player/VideoPlayerController.cpp
    src/player/VideoPlayerController.h
    src/transcode/VideoTranscodeService.cpp
    src/transcode/VideoTranscodeService.h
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

if(CMAKE_BUILD_TYPE STREQUAL "Debug"
   OR VIDEOMAGIC_ENABLE_PLAYBACK_DIAGNOSTICS)
    target_compile_definitions(VideoMagic PRIVATE
        VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    )
endif()

set(VIDEOMAGIC_FFPROBE_SOURCE
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ffmpeg/bin/ffprobe.exe"
)
set(VIDEOMAGIC_FFMPEG_SOURCE
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ffmpeg/bin/ffmpeg.exe"
)

if(NOT EXISTS "${VIDEOMAGIC_FFPROBE_SOURCE}")
    message(FATAL_ERROR
        "Required ffprobe executable was not found: ${VIDEOMAGIC_FFPROBE_SOURCE}"
    )
endif()

if(NOT EXISTS "${VIDEOMAGIC_FFMPEG_SOURCE}")
    message(FATAL_ERROR
        "Required ffmpeg executable was not found: ${VIDEOMAGIC_FFMPEG_SOURCE}"
    )
endif()

add_custom_command(TARGET VideoMagic POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:VideoMagic>/tools/ffmpeg/bin"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${VIDEOMAGIC_FFPROBE_SOURCE}"
        "$<TARGET_FILE_DIR:VideoMagic>/tools/ffmpeg/bin/ffprobe.exe"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${VIDEOMAGIC_FFMPEG_SOURCE}"
        "$<TARGET_FILE_DIR:VideoMagic>/tools/ffmpeg/bin/ffmpeg.exe"
    COMMENT "Copying ffmpeg and ffprobe to the VideoMagic runtime directory"
    VERBATIM
)
