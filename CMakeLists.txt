cmake_minimum_required(VERSION 3.20)
project(PulseWave VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(PULSE_STATIC_RUNTIME "Link MSVC runtime statically (/MT) for standalone binaries" ON)

enable_testing()

add_library(pulse_core STATIC
    src/core/fft.cpp
    src/core/audio_analyzer.cpp
    src/core/media_session_logic.cpp
    src/core/themes.cpp
)

target_include_directories(pulse_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if(MSVC)
    target_compile_options(pulse_core PRIVATE /W4 /utf-8 /permissive- /Zc:__cplusplus)
else()
    target_compile_options(pulse_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(pulse_tests
    tests/test_main.cpp
    tests/test_dsp.cpp
    tests/test_media_theme.cpp
)

target_link_libraries(pulse_tests PRIVATE pulse_core)

if(MSVC)
    target_compile_options(pulse_tests PRIVATE /W4 /utf-8 /permissive- /Zc:__cplusplus)
else()
    target_compile_options(pulse_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_test(NAME pulse_unit_tests COMMAND pulse_tests)

if(WIN32 AND MSVC)
    add_executable(PulseWave WIN32
        src/main.cpp
        src/win/wasapi_capture.cpp
        src/win/smtc_client.cpp
        src/win/visualizer_window.cpp
    )

    target_link_libraries(PulseWave PRIVATE
        pulse_core
        d2d1
        dwrite
        dwmapi
        windowscodecs
        ole32
        avrt
        winmm
        shell32
        user32
        gdi32
        WindowsApp
    )

    target_compile_options(PulseWave PRIVATE
        /W4
        /utf-8
        /permissive-
        /Zc:__cplusplus
        /await:strict
    )
    target_compile_definitions(PulseWave PRIVATE UNICODE _UNICODE)

    if(PULSE_STATIC_RUNTIME)
        set_property(TARGET pulse_core pulse_tests PulseWave PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
endif()
