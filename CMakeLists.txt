cmake_minimum_required(VERSION 3.24)
cmake_policy(SET CMP0091 NEW)
project(NaxAutoLoot LANGUAGES CXX ASM_MASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT MSVC)
    message(FATAL_ERROR "NaxAutoLoot targets Windows x64 with MSVC.")
endif()

add_compile_options(
    $<$<COMPILE_LANGUAGE:CXX>:/W4>
    $<$<COMPILE_LANGUAGE:CXX>:/utf-8>
    $<$<COMPILE_LANGUAGE:CXX>:/permissive->
    $<$<COMPILE_LANGUAGE:CXX>:/EHsc>
)
add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)

# Lightweight System32 winmm.dll proxy + ASI loader
add_library(winmm SHARED
    src/loader/winmm_proxy.cpp
    src/loader/winmm_stubs.asm
    src/loader/winmm.def
)
target_link_options(winmm PRIVATE $<$<CONFIG:Release>:/DEBUG:NONE /OPT:REF /OPT:ICF>)

# Pure logic library shared between NaxAutoLoot.asi and native unit tests
add_library(nax_autoloot_core STATIC
    src/autoloot/aob_scanner.cpp
    src/autoloot/config.cpp
    src/autoloot/localization.cpp
    src/autoloot/logger.cpp
    src/autoloot/loot_engine.cpp
    src/autoloot/ui_sound.cpp
)
target_include_directories(nax_autoloot_core PUBLIC src/autoloot)

# Main ASI plugin: NaxAutoLoot.asi
add_library(NaxAutoLoot SHARED
    src/autoloot/game_api.cpp
    src/autoloot/overlay_menu.cpp
    src/autoloot/dllmain.cpp
)
target_link_libraries(NaxAutoLoot PRIVATE nax_autoloot_core user32 gdi32)
target_include_directories(NaxAutoLoot PRIVATE src/autoloot)
set_target_properties(NaxAutoLoot PROPERTIES
    OUTPUT_NAME "NaxAutoLoot"
    SUFFIX ".asi"
)
target_link_options(NaxAutoLoot PRIVATE $<$<CONFIG:Release>:/DEBUG:NONE /OPT:REF /OPT:ICF>)

# Native C++ unit test executable (Nax-AutoLoot)
add_executable(nax_autoloot_tests
    tests/test_main.cpp
)
target_link_libraries(nax_autoloot_tests PRIVATE nax_autoloot_core)
target_include_directories(nax_autoloot_tests PRIVATE src/autoloot)
