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
include(GNUInstallDirs)

# ---------------------------------------------------------------------------
# Tainah engine (native): Tainah + its audio-model core + WORLD, built in-tree
# ---------------------------------------------------------------------------
find_package(Threads REQUIRED)

file(GLOB UTAU_WORLD_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/world/src/*.cpp)
add_library(world_core STATIC ${UTAU_WORLD_SOURCES})
target_include_directories(world_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/world/src)
# No LTO for WORLD: avoids a GCC false-positive -Wstringop-overflow in dio.cpp at link time
set_target_properties(world_core PROPERTIES POSITION_INDEPENDENT_CODE ON INTERPROCEDURAL_OPTIMIZATION OFF)
target_compile_options(world_core PRIVATE -w $<$<NOT:$<CONFIG:Debug>>:-O3>)

set(UTAU_TAINAH_CORE ${CMAKE_CURRENT_SOURCE_DIR}/src/tainah/core)
add_library(tainah_engine STATIC
    src/tainah/tainah.cpp
    src/tainah/tainah.h
    src/tainah/tainah_timing.h
    ${UTAU_TAINAH_CORE}/src/AudioModel/AudioModel.cpp
    ${UTAU_TAINAH_CORE}/src/AudioModel/Synthesis/Synthesis.cpp
    ${UTAU_TAINAH_CORE}/src/AudioModel/WorldModule/WorldModule.cpp
)
target_include_directories(tainah_engine
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/tainah
    PRIVATE ${UTAU_TAINAH_CORE}/src ${UTAU_TAINAH_CORE}/lib/ColorCout)
target_compile_definitions(tainah_engine PRIVATE MOTOR_TAINAH_BUILD)
target_link_libraries(tainah_engine PRIVATE world_core Threads::Threads)
set_target_properties(tainah_engine PROPERTIES POSITION_INDEPENDENT_CODE ON)
# Tainah core keeps its own (older) warning profile out of ours
set_source_files_properties(
    ${UTAU_TAINAH_CORE}/src/AudioModel/AudioModel.cpp
    ${UTAU_TAINAH_CORE}/src/AudioModel/Synthesis/Synthesis.cpp
    ${UTAU_TAINAH_CORE}/src/AudioModel/WorldModule/WorldModule.cpp
    PROPERTIES COMPILE_OPTIONS "-w")
target_compile_options(tainah_engine PRIVATE $<$<NOT:$<CONFIG:Debug>>:-O3>)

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
)

target_link_libraries(utau_audio PUBLIC
    utau_core
    tainah_engine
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
    src/ui/MainWindowLayers.cpp
    src/ui/MainWindowProject.cpp
    src/ui/MainWindowSetup.cpp
    src/ui/OtoEditorWidget.cpp
    src/ui/OtoEditorWidget.hpp
    src/ui/PianoRollWidget.cpp
    src/ui/WaveformWidget.cpp
    src/ui/WaveformWidget.hpp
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


add_test(NAME CoreTests COMMAND utau_core_tests)

add_executable(tainah_abi_test tests/tainah/tainah_abi_test.cpp)
target_link_libraries(tainah_abi_test PRIVATE tainah_engine Threads::Threads)
add_test(NAME TainahAbi COMMAND tainah_abi_test)

add_executable(tainah_timing_test tests/tainah/tainah_timing_test.cpp)
target_include_directories(tainah_timing_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/tainah)
add_test(NAME TainahTiming COMMAND tainah_timing_test)

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
install(TARGETS utau-rt RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/tainah/LICENSE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/tainah/NOTICE.md
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/utau-rt/tainah)
install(FILES ${UTAU_TAINAH_CORE}/LICENSE
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/utau-rt/tainah-core)
install(FILES ${UTAU_TAINAH_CORE}/lib/ColorCout/LICENSE
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/utau-rt/colorcout)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/world/LICENSE.txt
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/utau-rt/world)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/wavtool-yawu/COPYING
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/utau-rt/wavtool-yawu)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/data/utau-rt.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/data/utau-rt.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
