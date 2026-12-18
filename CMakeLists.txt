cmake_minimum_required(VERSION 3.20)
project(PulseWave VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(PULSE_STATIC_RUNTIME "Link MSVC runtime statically (/MT) for standalone binaries" ON)

enable_testing()

add_library(pulse_core STATIC
    src/core/app_config.cpp
    src/core/audio_analyzer.cpp
    src/core/audio_filter.cpp
    src/core/fft.cpp
    src/core/media_session_logic.cpp
    src/core/themes.cpp
    src/core/ui_layout.cpp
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
    tests/test_app_config.cpp
    tests/test_audio_filter.cpp
    tests/test_dsp.cpp
    tests/test_media_theme.cpp
    tests/test_ui_layout.cpp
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
elseif(UNIX)
    find_package(SDL2 QUIET)
    find_package(OpenGL REQUIRED)
    find_package(Threads REQUIRED)
    find_package(PkgConfig QUIET)

    if(NOT SDL2_FOUND AND PKG_CONFIG_FOUND)
        pkg_check_modules(SDL2_PKG REQUIRED sdl2)
    endif()

    if(SDL2_FOUND OR SDL2_PKG_FOUND)
        add_executable(PulseWave
            src/unix/main_unix.cpp
            src/unix/unix_audio.cpp
            src/unix/unix_media.cpp
            src/unix/sdl_gl_window.cpp
        )

        target_link_libraries(PulseWave PRIVATE
            pulse_core
            OpenGL::GL
            Threads::Threads
        )

        if(TARGET SDL2::SDL2)
            target_link_libraries(PulseWave PRIVATE SDL2::SDL2)
        else()
            target_include_directories(PulseWave PRIVATE ${SDL2_INCLUDE_DIRS} ${SDL2_PKG_INCLUDE_DIRS})
            target_link_libraries(PulseWave PRIVATE ${SDL2_LIBRARIES} ${SDL2_PKG_LINK_LIBRARIES})
        endif()

        find_package(SDL2_ttf QUIET)
        if(NOT SDL2_ttf_FOUND AND PKG_CONFIG_FOUND)
            pkg_check_modules(SDL2_TTF_PKG QUIET SDL2_ttf)
        endif()
        if(TARGET SDL2_ttf::SDL2_ttf)
            target_compile_definitions(PulseWave PRIVATE PULSE_HAS_SDL2_TTF)
            target_link_libraries(PulseWave PRIVATE SDL2_ttf::SDL2_ttf)
        elseif(SDL2_TTF_PKG_FOUND)
            target_compile_definitions(PulseWave PRIVATE PULSE_HAS_SDL2_TTF)
            target_include_directories(PulseWave PRIVATE ${SDL2_TTF_PKG_INCLUDE_DIRS})
            target_link_libraries(PulseWave PRIVATE ${SDL2_TTF_PKG_LINK_LIBRARIES})
        endif()

        if(NOT APPLE AND PKG_CONFIG_FOUND)
            pkg_check_modules(PULSE_SIMPLE QUIET libpulse-simple)
            if(PULSE_SIMPLE_FOUND)
                target_compile_definitions(PulseWave PRIVATE PULSE_HAS_PULSEAUDIO)
                target_include_directories(PulseWave PRIVATE ${PULSE_SIMPLE_INCLUDE_DIRS})
                target_link_libraries(PulseWave PRIVATE ${PULSE_SIMPLE_LINK_LIBRARIES})
            endif()
        endif()

        target_compile_options(PulseWave PRIVATE -Wall -Wextra -Wpedantic)
    else()
        message(STATUS "SDL2 not found: skipping PulseWave GUI target on UNIX (pulse_core & pulse_tests enabled)")
    endif()
endif()
