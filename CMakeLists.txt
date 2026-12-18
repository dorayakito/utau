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
# Tainah engine (libtainah_motor): prebuilt binary or built from source
# ---------------------------------------------------------------------------
set(UTAU_TAINAH_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/tainah-rt)
set(UTAU_TAINAH_PREBUILT ${CMAKE_CURRENT_SOURCE_DIR}/third_party/tainah-dist/libtainah_motor.so.1
    CACHE FILEPATH "Prebuilt libtainah_motor.so.1 (only used when UTAU_BUILD_TAINAH is OFF)")

# The bundled prebuilt library is aarch64-only: build from source anywhere else.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$" AND EXISTS ${UTAU_TAINAH_PREBUILT})
    set(_utau_tainah_default OFF)
else()
    set(_utau_tainah_default ON)
endif()
option(UTAU_BUILD_TAINAH "Build libtainah_motor from third_party/tainah-rt instead of using the prebuilt binary"
       ${_utau_tainah_default})

add_library(tainah_motor SHARED IMPORTED GLOBAL)
if(UTAU_BUILD_TAINAH)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_package(Git REQUIRED)
    set(UTAU_TAINAH_LIB_DIR ${CMAKE_BINARY_DIR}/tainah)
    set(UTAU_TAINAH_LIB ${UTAU_TAINAH_LIB_DIR}/libtainah_motor.so.1)
    # build.py fetches the WORLD-based synthesis base (pinned revision) on first run,
    # compiles it with the Tainah adapter and runs Tainah's ABI/CLI tests.
    add_custom_command(
        OUTPUT ${UTAU_TAINAH_LIB}
        COMMAND ${Python3_EXECUTABLE} ${UTAU_TAINAH_SOURCE_DIR}/build.py --output ${UTAU_TAINAH_LIB_DIR}
        WORKING_DIRECTORY ${UTAU_TAINAH_SOURCE_DIR}
        DEPENDS
            ${UTAU_TAINAH_SOURCE_DIR}/build.py
            ${UTAU_TAINAH_SOURCE_DIR}/src/Tainah/tainah.cpp
            ${UTAU_TAINAH_SOURCE_DIR}/src/Tainah/tainah.h
        COMMENT "Building Tainah engine from source (first run downloads the synthesis base)"
        USES_TERMINAL
        VERBATIM)
    add_custom_target(tainah_motor_build DEPENDS ${UTAU_TAINAH_LIB})
    add_dependencies(tainah_motor tainah_motor_build)
    message(STATUS "Tainah: building from source -> ${UTAU_TAINAH_LIB}")
else()
    set(UTAU_TAINAH_LIB ${UTAU_TAINAH_PREBUILT})
    get_filename_component(UTAU_TAINAH_LIB_DIR ${UTAU_TAINAH_LIB} DIRECTORY)
    message(STATUS "Tainah: using prebuilt ${UTAU_TAINAH_LIB}")
endif()
set_target_properties(tainah_motor PROPERTIES
    IMPORTED_LOCATION ${UTAU_TAINAH_LIB}
    IMPORTED_SONAME libtainah_motor.so.1
    INTERFACE_INCLUDE_DIRECTORIES ${UTAU_TAINAH_SOURCE_DIR}/src/Tainah)

# Installed layout: bin/utau-rt + lib/utau-rt/libtainah_motor.so.1 (private library)
set(UTAU_PRIVATE_LIBDIR ${CMAKE_INSTALL_LIBDIR}/utau-rt)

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
    tainah_motor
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
    BUILD_RPATH "${UTAU_TAINAH_LIB_DIR}"
    INSTALL_RPATH "$ORIGIN/../${UTAU_PRIVATE_LIBDIR}"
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
    BUILD_RPATH "${UTAU_TAINAH_LIB_DIR}"
)

add_test(NAME CoreTests COMMAND utau_core_tests)

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
install(TARGETS utau-rt RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES ${UTAU_TAINAH_LIB} DESTINATION ${UTAU_PRIVATE_LIBDIR})
install(FILES
    ${UTAU_TAINAH_SOURCE_DIR}/LICENSE
    ${UTAU_TAINAH_SOURCE_DIR}/NOTICE.md
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/utau-rt/tainah-rt)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/wavtool-yawu/COPYING
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/utau-rt/wavtool-yawu)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/data/utau-rt.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/data/utau-rt.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
