cmake_minimum_required(VERSION 3.21)
project(utau-rt VERSION 0.1.0 LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CheckIPOSupported)
check_ipo_supported(RESULT UTAU_HAS_IPO)
if(UTAU_HAS_IPO AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
endif()

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets OpenGL OpenGLWidgets Test)

add_library(utau_core STATIC
    src/core/Encoding.cpp
    src/core/Encoding.hpp
    src/core/FrqFile.cpp
    src/core/FrqFile.hpp
    src/core/JapanesePhonemizer.cpp
    src/core/JapanesePhonemizer.hpp
    src/core/Models.hpp
    src/core/OtoParser.cpp
    src/core/OtoParser.hpp
    src/core/PitchCurve.cpp
    src/core/PitchCurve.hpp
    src/core/PrefixMap.cpp
    src/core/PrefixMap.hpp
    src/core/StringUtils.hpp
    src/core/UstParser.cpp
    src/core/UstParser.hpp
    src/core/UstWriter.cpp
    src/core/UstWriter.hpp
    src/core/UtauPitchCodec.cpp
    src/core/UtauPitchCodec.hpp
    src/core/UtauPlugin.cpp
    src/core/UtauPlugin.hpp
    src/core/WavFile.cpp
    src/core/WavFile.hpp
)

target_include_directories(utau_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_options(utau_core PRIVATE
    -Wall -Wextra -Wpedantic
    $<$<NOT:$<CONFIG:Debug>>:-O2 -ffunction-sections -fdata-sections>
)

add_library(utau_audio STATIC
    src/audio/AudioPlayer.cpp
    src/audio/AudioPlayer.hpp
    src/audio/Resampler.cpp
    src/audio/Resampler.hpp
    src/audio/SynthEngine.cpp
    src/audio/SynthEngine.hpp
    src/audio/VoicebankCache.cpp
    src/audio/VoicebankCache.hpp
    src/audio/Wavtool.cpp
    src/audio/Wavtool.hpp
    src/audio/miniaudio_impl.cpp
)

target_include_directories(utau_audio PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/tainah-rt/src/Tainah
)

target_link_libraries(utau_audio PUBLIC
    utau_core
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/tainah-dist/libtainah_motor.so.1
    dl
    pthread
    m
)

target_compile_options(utau_audio PRIVATE
    -Wall -Wextra -Wpedantic
    $<$<NOT:$<CONFIG:Debug>>:-O2 -ffunction-sections -fdata-sections>
)

add_executable(utau-rt
    src/main.cpp
    src/ui/MainWindow.cpp
    src/ui/MainWindow.hpp
    src/ui/OtoEditorWidget.cpp
    src/ui/OtoEditorWidget.hpp
    src/ui/PianoRollWidget.cpp
    src/ui/PianoRollWidget.hpp
    src/ui/SettingsDialog.cpp
    src/ui/SettingsDialog.hpp
    src/ui/VoicebankDialogs.cpp
    src/ui/VoicebankDialogs.hpp
)

target_link_libraries(utau-rt PRIVATE
    utau_core
    utau_audio
    Qt6::Core
    Qt6::Gui
    Qt6::OpenGL
    Qt6::OpenGLWidgets
    Qt6::Widgets
)

set_target_properties(utau-rt PROPERTIES
    BUILD_RPATH "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tainah-dist"
)

target_compile_options(utau-rt PRIVATE
    -Wall -Wextra -Wpedantic
    $<$<NOT:$<CONFIG:Debug>>:-O2 -ffunction-sections -fdata-sections>
)

target_link_options(utau-rt PRIVATE
    $<$<NOT:$<CONFIG:Debug>>:-Wl,--gc-sections -Wl,-O1 -s>
)

enable_testing()

add_executable(utau_core_tests
    tests/CoreTests.cpp
)

target_link_libraries(utau_core_tests PRIVATE
    utau_core
    utau_audio
    Qt6::Core
    Qt6::Test
)

set_target_properties(utau_core_tests PROPERTIES
    BUILD_RPATH "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tainah-dist"
)

add_test(NAME CoreTests COMMAND utau_core_tests)
