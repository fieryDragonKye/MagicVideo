cmake_minimum_required(VERSION 3.21)

project(VideoMagic VERSION 0.2.0 LANGUAGES CXX)

option(VIDEOMAGIC_PORTABLE "Use the runtime manifest next to the executable" OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_AUTORCC ON)

option(VIDEOMAGIC_ENABLE_PLAYBACK_DIAGNOSTICS
    "Enable playback-only diagnostic entry points"
    OFF
)

option(VIDEOMAGIC_DARK_TITLE_BAR
    "Use dark native title bars for the Windows main and pixel point windows"
    OFF
)

option(VIDEOMAGIC_USE_LIBMPV
    "Use the experimental libmpv basic-playback backend instead of Qt Multimedia"
    OFF
)

option(VIDEOMAGIC_BUILD_PLAYBACK_TESTS
    "Build the focused playback-backend smoke test"
    OFF
)

option(VIDEOMAGIC_LIBMPV_INDEXED
    "Enable isolated libmpv indexed source-frame location without frame export"
    OFF
)
if(VIDEOMAGIC_LIBMPV_INDEXED AND NOT VIDEOMAGIC_USE_LIBMPV)
    message(FATAL_ERROR "Indexed location requires the optional libmpv backend")
endif()

find_package(Qt6 6.11 REQUIRED COMPONENTS
    Core
    Gui
    Widgets
)
if(NOT VIDEOMAGIC_USE_LIBMPV)
    find_package(Qt6 6.11 REQUIRED COMPONENTS Multimedia MultimediaWidgets)
endif()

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
    src/media/LocalFileFingerprint.h
    src/media/MediaProbeService.cpp
    src/media/MediaProbeService.h
    src/player/PlaybackTypes.h
    src/player/VideoPlayerController.cpp
    src/player/VideoPlayerController.h
    src/transcode/VideoTranscodeService.cpp
    src/transcode/VideoTranscodeService.h
    src/ui/AuroraBackground.cpp
    src/ui/AuroraBackground.h
    src/ui/AuroraControls.cpp
    src/ui/AuroraControls.h
    src/ui/MainWindow.cpp
    src/ui/MainWindow.h
    src/ui/NativeTitleBar.h
    resources/resources.qrc
)

target_include_directories(VideoMagic PRIVATE
    src
)

target_link_libraries(VideoMagic PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
)
if(WIN32 AND VIDEOMAGIC_DARK_TITLE_BAR)
    target_compile_definitions(VideoMagic PRIVATE VIDEOMAGIC_DARK_TITLE_BAR)
    target_link_libraries(VideoMagic PRIVATE dwmapi)
endif()
if(NOT VIDEOMAGIC_USE_LIBMPV)
    target_link_libraries(VideoMagic PRIVATE
        Qt6::Multimedia Qt6::MultimediaWidgets)
endif()

if(VIDEOMAGIC_USE_LIBMPV)
    if(NOT WIN32 OR NOT MINGW)
        message(FATAL_ERROR "The bundled libmpv package requires Windows MinGW")
    endif()
    set(LIBMPV_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libmpv"
        CACHE PATH "Path to the libmpv development package")
    set(LIBMPV_INCLUDE_DIR "${LIBMPV_ROOT}/include"
        CACHE PATH "Path containing the mpv Client API headers")
    if(NOT EXISTS "${LIBMPV_INCLUDE_DIR}/mpv/client.h")
        message(FATAL_ERROR "Missing libmpv Client API headers: ${LIBMPV_INCLUDE_DIR}")
    endif()
    foreach(requiredFile libmpv.dll.a libmpv-2.dll)
        if(NOT EXISTS "${LIBMPV_ROOT}/${requiredFile}")
            message(FATAL_ERROR "Missing libmpv dependency: ${LIBMPV_ROOT}/${requiredFile}")
        endif()
    endforeach()
    add_library(VideoMagicMpv SHARED IMPORTED)
    set_target_properties(VideoMagicMpv PROPERTIES
        IMPORTED_IMPLIB "${LIBMPV_ROOT}/libmpv.dll.a"
        IMPORTED_LOCATION "${LIBMPV_ROOT}/libmpv-2.dll"
        INTERFACE_INCLUDE_DIRECTORIES "${LIBMPV_INCLUDE_DIR}")
    if(VIDEOMAGIC_LIBMPV_INDEXED)
        find_package(Qt6 6.11 REQUIRED COMPONENTS Concurrent)
        target_link_libraries(VideoMagic PRIVATE Qt6::Concurrent)
        target_sources(VideoMagic PRIVATE src/ui/PixelPointDialog.cpp src/ui/PixelPointDialog.h)
        set(VIDEOMAGIC_MPV_RUNTIME_MANIFEST "" CACHE FILEPATH
            "Runtime manifest for the isolated indexed candidate")
        if(NOT EXISTS "${VIDEOMAGIC_MPV_RUNTIME_MANIFEST}")
            message(FATAL_ERROR "Indexed location requires an isolated runtime manifest")
        endif()
        target_compile_definitions(VideoMagicMpv INTERFACE
            VIDEOMAGIC_LIBMPV_INDEXED
            WIN32_LEAN_AND_MEAN NOMINMAX)
        if(VIDEOMAGIC_PORTABLE)
            target_compile_definitions(VideoMagicMpv INTERFACE VIDEOMAGIC_PORTABLE)
            add_executable(VideoMagicLauncher WIN32 tools/PortableLauncher.cpp)
            set_target_properties(VideoMagicLauncher PROPERTIES AUTOMOC OFF AUTOUIC OFF)
            target_link_options(VideoMagicLauncher PRIVATE -municode -static)
            add_dependencies(VideoMagic VideoMagicLauncher)
        else()
            target_compile_definitions(VideoMagicMpv INTERFACE
                VIDEOMAGIC_MPV_RUNTIME_MANIFEST="${VIDEOMAGIC_MPV_RUNTIME_MANIFEST}")
        endif()
        target_link_libraries(VideoMagicMpv INTERFACE psapi)
    endif()
    target_sources(VideoMagic PRIVATE
        src/player/MpvPlaybackBackend.cpp
        src/player/MpvPlaybackBackend.h)
    target_compile_definitions(VideoMagic PRIVATE VIDEOMAGIC_USE_LIBMPV)
    target_link_libraries(VideoMagic PRIVATE VideoMagicMpv)
    add_custom_command(TARGET VideoMagic POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${LIBMPV_ROOT}/libmpv-2.dll"
            "$<TARGET_FILE_DIR:VideoMagic>/libmpv-2.dll"
        VERBATIM)
endif()

if(CMAKE_BUILD_TYPE STREQUAL "Debug"
   OR VIDEOMAGIC_ENABLE_PLAYBACK_DIAGNOSTICS)
    target_compile_definitions(VideoMagic PRIVATE
        VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    )
endif()

if(VIDEOMAGIC_BUILD_PLAYBACK_TESTS)
    find_package(Qt6 6.11 REQUIRED COMPONENTS Test)
    qt_add_executable(VideoMagicPixelPointTest
        tests/ui/PixelPointDialogTest.cpp
        src/ui/PixelPointDialog.cpp
        src/ui/PixelPointDialog.h)
    target_include_directories(VideoMagicPixelPointTest PRIVATE src)
    target_link_libraries(VideoMagicPixelPointTest PRIVATE Qt6::Test Qt6::Widgets)
    enable_testing()
    add_test(NAME PixelPointDialog COMMAND VideoMagicPixelPointTest -platform offscreen)
    if(WIN32 AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
        get_filename_component(compiler_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set_tests_properties(PixelPointDialog PROPERTIES ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${compiler_bin};PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
    endif()
    if(WIN32 AND VIDEOMAGIC_DARK_TITLE_BAR)
        target_compile_definitions(VideoMagicPixelPointTest PRIVATE VIDEOMAGIC_DARK_TITLE_BAR)
        target_link_libraries(VideoMagicPixelPointTest PRIVATE dwmapi gdi32)
    endif()

    qt_add_executable(VideoMagicPlaybackSmoke
        tests/player/PlaybackBackendSmoke.cpp
        src/player/VideoPlayerController.cpp
        src/player/VideoPlayerController.h)
    target_include_directories(VideoMagicPlaybackSmoke PRIVATE src)
    target_link_libraries(VideoMagicPlaybackSmoke PRIVATE
        Qt6::Test Qt6::Widgets)
    if(NOT VIDEOMAGIC_USE_LIBMPV)
        target_link_libraries(VideoMagicPlaybackSmoke PRIVATE
            Qt6::Multimedia Qt6::MultimediaWidgets)
    endif()
    target_compile_definitions(VideoMagicPlaybackSmoke PRIVATE
        VIDEOMAGIC_TEST_MEDIA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/media/generated")
    if(VIDEOMAGIC_USE_LIBMPV)
        target_sources(VideoMagicPlaybackSmoke PRIVATE
            src/frame/FrameIndexService.cpp
            src/frame/FrameIndexService.h
            src/player/MpvPlaybackBackend.cpp
            src/player/MpvPlaybackBackend.h)
        target_compile_definitions(VideoMagicPlaybackSmoke PRIVATE
            VIDEOMAGIC_USE_LIBMPV VIDEOMAGIC_PLAYBACK_TEST_PROBE
            VIDEOMAGIC_TEST_FFMPEG="${CMAKE_CURRENT_SOURCE_DIR}/third_party/ffmpeg/bin/ffmpeg.exe"
            VIDEOMAGIC_TEST_FFPROBE="${CMAKE_CURRENT_SOURCE_DIR}/third_party/ffmpeg/bin/ffprobe.exe")
        target_link_libraries(VideoMagicPlaybackSmoke PRIVATE VideoMagicMpv)
        add_custom_command(TARGET VideoMagicPlaybackSmoke POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${LIBMPV_ROOT}/libmpv-2.dll"
                "$<TARGET_FILE_DIR:VideoMagicPlaybackSmoke>/libmpv-2.dll"
            VERBATIM)
    endif()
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
