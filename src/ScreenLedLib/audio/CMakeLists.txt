cmake_minimum_required(VERSION 3.16)
project(audio_viz LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# --- Analysis only: FFT, bands, gain control, colors. No OS or Qt dependencies. ---
add_library(audio_viz_analysis STATIC audio_analyzer.cpp)
target_include_directories(audio_viz_analysis PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(audio_viz_analysis PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_include_directories(audio_viz_analysis PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../../../ThirdParty)
target_link_libraries(audio_viz_analysis PUBLIC Qt${QT_VERSION_MAJOR}::Widgets)
target_link_libraries(audio_viz_analysis PUBLIC Qt${QT_VERSION_MAJOR}::Core)

# --- Self-test with synthetic audio (no sound card needed) ---
enable_testing()
add_executable(analyzer_test tests/analyzer_test.cpp)
target_link_libraries(analyzer_test PRIVATE audio_viz_analysis)
add_test(NAME analyzer_test COMMAND analyzer_test)

# --- Capture backends: WASAPI on Windows, PulseAudio/PipeWire on Linux ---
option(AUDIO_VIZ_BUILD_CAPTURE "Build the platform capture backend" ON)
if(AUDIO_VIZ_BUILD_CAPTURE)
    add_library(audio_viz_core STATIC)
    target_link_libraries(audio_viz_core PUBLIC audio_viz_analysis)
    if(WIN32)
        target_sources(audio_viz_core PRIVATE windows_capture.cpp)
        target_link_libraries(audio_viz_core PUBLIC ole32 winmm)
    else()
        find_package(Threads REQUIRED)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(PULSE REQUIRED IMPORTED_TARGET libpulse)   # Debian/Ubuntu: libpulse-dev
        target_sources(audio_viz_core PRIVATE linux_capture.cpp)
        target_link_libraries(audio_viz_core PUBLIC PkgConfig::PULSE Threads::Threads)
    endif()

    # --- AudioWorker (QThread) ---
    option(AUDIO_VIZ_BUILD_WORKER "Build AudioWorker (needs Qt)" ON)
    if(AUDIO_VIZ_BUILD_WORKER)
        find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core)
        find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core)
        set(CMAKE_AUTOMOC ON)
        add_library(audio_worker STATIC audio_worker.cpp audio_worker.h)
        target_link_libraries(audio_worker PUBLIC audio_viz_core Qt${QT_VERSION_MAJOR}::Core)
    endif()
endif()
