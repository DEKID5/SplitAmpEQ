cmake_minimum_required(VERSION 3.20)
project(SplitAmpEQ LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(SplitAmpEQ WIN32
    src/main.cpp
    src/dsp_engine.cpp
    src/audio_engine.cpp
    src/presets.cpp
    src/bt_receiver.cpp
    src/app.rc
)

target_include_directories(SplitAmpEQ PRIVATE src)
target_compile_definitions(SplitAmpEQ PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)

if(MSVC)
    target_compile_options(SplitAmpEQ PRIVATE /O2 /W4 /EHsc /utf-8)
    target_link_options(SplitAmpEQ PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:wWinMainCRTStartup)
endif()

target_link_libraries(SplitAmpEQ PRIVATE
    ole32
    uuid
    mmdevapi
    avrt
    comctl32
    comdlg32
    gdi32
    gdiplus
    user32
    shell32
    dwmapi
    windowsapp
)

# Standalone DSP & APO verification test (console)
add_executable(dsp_test
    tests/dsp_test.cpp
    src/dsp_engine.cpp
    src/presets.cpp
)
target_include_directories(dsp_test PRIVATE src)
target_compile_definitions(dsp_test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    target_compile_options(dsp_test PRIVATE /O2 /W4 /EHsc /utf-8)
endif()
