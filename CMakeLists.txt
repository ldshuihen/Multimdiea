cmake_minimum_required(VERSION 3.24)
project(MultimediaWorkbench VERSION 3.5.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# Auto-locate local deps/ SDKs if present
set(LOCAL_QT_PREFIX "${CMAKE_SOURCE_DIR}/deps/qt/6.8.3/mingw_64")
if(EXISTS "${LOCAL_QT_PREFIX}" AND NOT DEFINED CMAKE_PREFIX_PATH)
    list(APPEND CMAKE_PREFIX_PATH "${LOCAL_QT_PREFIX}")
endif()

set(FFMPEG_ROOT "${CMAKE_SOURCE_DIR}/deps/ffmpeg" CACHE PATH "Path to FFmpeg shared SDK root")
set(MPV_ROOT "${CMAKE_SOURCE_DIR}/deps/mpv" CACHE PATH "Path to libmpv dev SDK root")

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets OpenGLWidgets Network Test)

# Build whisper.cpp as a static CPU library (portable, zero external runtime DLLs)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_SERVER OFF CACHE BOOL "" FORCE)
set(GGML_OPENMP OFF CACHE BOOL "" FORCE)
set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_SOURCE_DIR}/deps/whisper.cpp" whisper_build EXCLUDE_FROM_ALL)

# Older MinGW-w64 toolchains (e.g. Qt 6.8's mingw1310_64) lack THREAD_POWER_THROTTLING_STATE
# in <windows.h>, which ggml-cpu.c enables whenever _WIN32_WINNT >= 0x0602.
if(WIN32 AND TARGET ggml-cpu)
    include(CheckCSourceCompiles)
    check_c_source_compiles("
        #include <windows.h>
        int main(void) {
            THREAD_POWER_THROTTLING_STATE s;
            s.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
            (void)ThreadPowerThrottling;
            return 0;
        }
    " MM_HAS_THREAD_POWER_THROTTLING)
    if(NOT MM_HAS_THREAD_POWER_THROTTLING)
        target_compile_definitions(ggml-cpu PRIVATE _WIN32_WINNT=0x0601 WINVER=0x0601)
    endif()
endif()

# Locate FFmpeg headers & libraries
find_path(FFMPEG_INCLUDE_DIR NAMES libavformat/avformat.h
    HINTS "${FFMPEG_ROOT}/include"
    REQUIRED)

find_library(AVFORMAT_LIB NAMES avformat libavformat avformat.dll.a
    HINTS "${FFMPEG_ROOT}/lib" "${FFMPEG_ROOT}/bin" REQUIRED)
find_library(AVCODEC_LIB NAMES avcodec libavcodec avcodec.dll.a
    HINTS "${FFMPEG_ROOT}/lib" "${FFMPEG_ROOT}/bin" REQUIRED)
find_library(SWRESAMPLE_LIB NAMES swresample libswresample swresample.dll.a
    HINTS "${FFMPEG_ROOT}/lib" "${FFMPEG_ROOT}/bin" REQUIRED)
find_library(SWSCALE_LIB NAMES swscale libswscale swscale.dll.a
    HINTS "${FFMPEG_ROOT}/lib" "${FFMPEG_ROOT}/bin" REQUIRED)
find_library(AVUTIL_LIB NAMES avutil libavutil avutil.dll.a
    HINTS "${FFMPEG_ROOT}/lib" "${FFMPEG_ROOT}/bin" REQUIRED)

# Locate libmpv headers & library
find_path(MPV_INCLUDE_DIR NAMES mpv/client.h
    HINTS "${MPV_ROOT}/include"
    REQUIRED)
find_library(MPV_LIB NAMES mpv libmpv libmpv.dll.a mpv.dll.a
    HINTS "${MPV_ROOT}/lib" "${MPV_ROOT}" "${MPV_ROOT}/bin"
    REQUIRED)

add_library(mm_core STATIC
    src/core/MediaTypes.hpp
    src/core/TimelineOps.hpp
    src/core/FFmpegRAII.hpp
    src/core/SimpleFFT.hpp
    src/core/AppLogger.hpp
    src/core/AppLogger.cpp
    src/core/CrashReporter.hpp
    src/core/CrashReporter.cpp
    src/core/AppSettings.hpp
    src/core/AppSettings.cpp
    src/core/ProjectFile.hpp
    src/core/ProjectFile.cpp
    src/core/QueuePersistence.hpp
    src/core/QueuePersistence.cpp
    src/core/MediaProbe.hpp
    src/core/MediaProbe.cpp
    src/core/WaveformCache.hpp
    src/core/WaveformCache.cpp
    src/core/WaveformExtractor.hpp
    src/core/WaveformExtractor.cpp
    src/core/AudioPcmWindowProvider.hpp
    src/core/AudioPcmWindowProvider.cpp
    src/core/SilenceDetector.hpp
    src/core/SilenceDetector.cpp
    src/core/SpeechTranscriber.hpp
    src/core/SpeechTranscriber.cpp
    src/core/AiSpeechService.hpp
    src/core/AiSpeechService.cpp
    src/core/WhisperModelDownloader.hpp
    src/core/WhisperModelDownloader.cpp
    src/core/TranscodeQueue.hpp
    src/core/TranscodeQueue.cpp
)

target_include_directories(mm_core PUBLIC
    "${CMAKE_SOURCE_DIR}/src"
    "${FFMPEG_INCLUDE_DIR}"
    "${CMAKE_SOURCE_DIR}/deps/whisper.cpp/include"
    "${CMAKE_SOURCE_DIR}/deps/whisper.cpp/ggml/include"
)

target_link_libraries(mm_core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Network
    "${AVFORMAT_LIB}"
    "${AVCODEC_LIB}"
    "${SWRESAMPLE_LIB}"
    "${SWSCALE_LIB}"
    "${AVUTIL_LIB}"
    whisper
)

if(WIN32)
    target_link_libraries(mm_core PUBLIC crypt32 dbghelp)
endif()

if(MSVC)
    target_compile_options(mm_core PRIVATE /W4 /utf-8)
else()
    target_compile_options(mm_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(MultimediaWorkbench WIN32
    src/main.cpp
    src/ui/MainWindow.hpp
    src/ui/MainWindow.cpp
    src/ui/StudioIcons.hpp
    src/ui/StudioSplitter.hpp
    src/ui/SubtitleStyleUiHelper.hpp
    src/ui/MpvVideoWidget.hpp
    src/ui/MpvVideoWidget.cpp
    src/ui/AudioStageWidget.hpp
    src/ui/AudioStageWidget.cpp
    src/ui/CollapsibleSection.hpp
    src/ui/SpectrumWidget.hpp
    src/ui/SpectrumWidget.cpp
    src/ui/WaveformWidget.hpp
    src/ui/WaveformWidget.cpp
    src/ui/MediaQueuePanel.hpp
    src/ui/MediaQueuePanel.cpp
    src/ui/ExportPanel.hpp
    src/ui/ExportPanel.cpp
    src/ui/SettingsDialog.hpp
    src/ui/SettingsDialog.cpp
    src/ui/SubtitleDialog.hpp
    src/ui/SubtitleDialog.cpp
    src/ui/ToastOverlay.hpp
    src/ui/VideoMergeDialog.hpp
    src/ui/VideoMergeDialog.cpp
    resources/resources.qrc
    resources/app.rc
)

target_include_directories(MultimediaWorkbench PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${MPV_INCLUDE_DIR}"
)

target_link_libraries(MultimediaWorkbench PRIVATE
    mm_core
    Qt6::Widgets
    Qt6::OpenGLWidgets
    "${MPV_LIB}"
)

if(WIN32)
    target_link_libraries(MultimediaWorkbench PRIVATE dwmapi shell32 ole32)
endif()

if(MSVC)
    target_compile_options(MultimediaWorkbench PRIVATE /W4 /utf-8)
else()
    target_compile_options(MultimediaWorkbench PRIVATE -Wall -Wextra)
endif()

# Deploy runtime DLLs alongside built executable on Windows
if(WIN32)
    file(GLOB FFMPEG_DLLS "${FFMPEG_ROOT}/bin/*.dll")
    if(FFMPEG_DLLS)
        add_custom_command(TARGET MultimediaWorkbench POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_DLLS} $<TARGET_FILE_DIR:MultimediaWorkbench>
            COMMENT "Copying FFmpeg runtime DLLs"
        )
    endif()

    if(EXISTS "${FFMPEG_ROOT}/bin/ffmpeg.exe")
        add_custom_command(TARGET MultimediaWorkbench POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FFMPEG_ROOT}/bin/ffmpeg.exe" $<TARGET_FILE_DIR:MultimediaWorkbench>
            COMMENT "Copying ffmpeg.exe sidecar"
        )
    endif()

    file(GLOB MPV_DLLS "${MPV_ROOT}/*.dll" "${MPV_ROOT}/bin/*.dll")
    if(MPV_DLLS)
        add_custom_command(TARGET MultimediaWorkbench POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MPV_DLLS} $<TARGET_FILE_DIR:MultimediaWorkbench>
            COMMENT "Copying libmpv runtime DLLs"
        )
    endif()

    find_program(WINDEPLOYQT_EXE windeployqt HINTS "${LOCAL_QT_PREFIX}/bin" "$ENV{QT_ROOT_DIR}/bin")
    if(WINDEPLOYQT_EXE)
        add_custom_command(TARGET MultimediaWorkbench POST_BUILD
            COMMAND "${WINDEPLOYQT_EXE}" --no-translations --no-opengl-sw "$<TARGET_FILE:MultimediaWorkbench>"
            COMMENT "Deploying Qt6 runtime dependencies"
        )
    endif()
endif()

# Tests
enable_testing()
add_executable(multimedia_tests
    tests/test_core.cpp
)
set_target_properties(multimedia_tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
)
target_link_libraries(multimedia_tests PRIVATE
    mm_core
    Qt6::Test
)
if(WIN32)
    if(FFMPEG_DLLS)
        add_custom_command(TARGET multimedia_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_DLLS} $<TARGET_FILE_DIR:multimedia_tests>
        )
    endif()
    if(EXISTS "${FFMPEG_ROOT}/bin/ffmpeg.exe")
        add_custom_command(TARGET multimedia_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FFMPEG_ROOT}/bin/ffmpeg.exe" $<TARGET_FILE_DIR:multimedia_tests>
        )
    endif()
    if(WINDEPLOYQT_EXE)
        add_custom_command(TARGET multimedia_tests POST_BUILD
            COMMAND "${WINDEPLOYQT_EXE}" --no-translations --no-opengl-sw "$<TARGET_FILE:multimedia_tests>"
        )
    endif()
endif()
add_test(NAME MultimediaCoreTests COMMAND multimedia_tests)

add_executable(multimedia_ui_tests
    tests/test_ui.cpp
    src/ui/CollapsibleSection.hpp
    src/ui/ExportPanel.hpp
    src/ui/ExportPanel.cpp
    src/ui/MediaQueuePanel.hpp
    src/ui/MediaQueuePanel.cpp
    src/ui/SettingsDialog.hpp
    src/ui/SettingsDialog.cpp
    src/ui/SpectrumWidget.hpp
    src/ui/SpectrumWidget.cpp
    src/ui/StudioIcons.hpp
    src/ui/StudioSplitter.hpp
    src/ui/SubtitleDialog.hpp
    src/ui/SubtitleDialog.cpp
    src/ui/SubtitleStyleUiHelper.hpp
    src/ui/ToastOverlay.hpp
    src/ui/VideoMergeDialog.hpp
    src/ui/VideoMergeDialog.cpp
    src/ui/WaveformWidget.hpp
    src/ui/WaveformWidget.cpp
)
set_target_properties(multimedia_ui_tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
)
target_include_directories(multimedia_ui_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
)
target_link_libraries(multimedia_ui_tests PRIVATE
    mm_core
    Qt6::Widgets
    Qt6::Test
)
if(WIN32 AND WINDEPLOYQT_EXE)
    add_custom_command(TARGET multimedia_ui_tests POST_BUILD
        COMMAND "${WINDEPLOYQT_EXE}" --no-translations --no-opengl-sw "$<TARGET_FILE:multimedia_ui_tests>"
    )
endif()
add_test(NAME MultimediaUiTests COMMAND multimedia_ui_tests)
if(NOT WIN32)
    set_tests_properties(MultimediaUiTests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )
endif()
