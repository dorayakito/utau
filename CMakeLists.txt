cmake_minimum_required(VERSION 3.21)
project(utau-rt VERSION 0.1.0 LANGUAGES C CXX)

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

# yaml-cpp reads USTX (OpenUtau) projects. Pinned release, fetched at configure time.
include(FetchContent)
# yaml-cpp 0.8.0 still declares an old cmake_minimum_required; accept it for this dependency only.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
set(YAML_CPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_CONTRIB OFF CACHE BOOL "" FORCE)
set(YAML_CPP_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(yaml-cpp
    GIT_REPOSITORY https://github.com/jbeder/yaml-cpp.git
    GIT_TAG 0.8.0
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(yaml-cpp)
# yaml-cpp 0.8.0 uses uint16_t without <cstdint>, which newer GCC no longer pulls in transitively.
target_compile_options(yaml-cpp PRIVATE -include cstdint)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network OpenGL OpenGLWidgets)
include(GNUInstallDirs)

# ---------------------------------------------------------------------------
# Tainah engine (native): Tainah + WORLD, built in-tree
# ---------------------------------------------------------------------------
find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
# Part of libc on glibc, a separate library on macOS.
find_package(Iconv REQUIRED)

file(GLOB UTAU_WORLD_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/world/src/*.cpp)
add_library(world_core STATIC ${UTAU_WORLD_SOURCES})
target_include_directories(world_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/world/src)
# No LTO for WORLD: avoids a GCC false-positive -Wstringop-overflow in dio.cpp at link time
set_target_properties(world_core PROPERTIES POSITION_INDEPENDENT_CODE ON INTERPROCEDURAL_OPTIMIZATION OFF)
target_compile_options(world_core PRIVATE -w $<$<NOT:$<CONFIG:Debug>>:-O3>)

add_library(tainah_engine STATIC
    src/tainah/tainah.h
    src/tainah/abi.cpp
    src/tainah/analysis_cache.cpp
    src/tainah/analysis_cache.h
    src/tainah/common.h
    src/tainah/formants.cpp
    src/tainah/formants.h
    src/tainah/options.cpp
    src/tainah/options.h
    src/tainah/pitch_curve.cpp
    src/tainah/pitch_curve.h
    src/tainah/render.cpp
    src/tainah/render.h
    src/tainah/timing.h
    src/tainah/world_model.cpp
    src/tainah/world_model.h
)
target_include_directories(tainah_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/tainah)
target_compile_definitions(tainah_engine PRIVATE MOTOR_TAINAH_BUILD)
target_link_libraries(tainah_engine PRIVATE world_core Threads::Threads)
set_target_properties(tainah_engine PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_options(tainah_engine PRIVATE $<$<NOT:$<CONFIG:Debug>>:-O3>)

# ---------------------------------------------------------------------------
# Classic engines (native): world4utau and macres, both from WORLD 0.0.4 (GPL-3.0)
# ---------------------------------------------------------------------------
add_library(pyin STATIC
    third_party/libpyin/pyin.c
    third_party/libpyin/yin.c
    third_party/libpyin/math-funcs.c
    third_party/libgvps/gvps_obsrv.c
    third_party/libgvps/gvps_sampled.c
)
target_include_directories(pyin PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_compile_definitions(pyin PRIVATE FP_TYPE=float)
set_target_properties(pyin PROPERTIES C_STANDARD 11 POSITION_INDEPENDENT_CODE ON INTERPROCEDURAL_OPTIMIZATION OFF)
target_compile_options(pyin PRIVATE -w $<$<NOT:$<CONFIG:Debug>>:-O3>)

add_library(classic_engines STATIC
    src/classic/macres.cpp
    src/classic/macres.hpp
    src/classic/w4u.cpp
    src/classic/w4u.hpp
    src/classic/world004.cpp
    src/classic/world004.hpp
)
target_include_directories(classic_engines PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(classic_engines PRIVATE world_core pyin)
target_compile_options(classic_engines PRIVATE -Wall -Wextra $<$<NOT:$<CONFIG:Debug>>:-O3>)

add_library(utau_core STATIC
    src/core/AtomicFile.cpp
    src/core/AtomicFile.hpp
    src/core/Archive.cpp
    src/core/Archive.hpp
    src/core/AutoPitch.cpp
    src/core/AutoPitch.hpp
    src/core/HarmonyGenerator.cpp
    src/core/HarmonyGenerator.hpp
    src/core/OnnxModel.cpp
    src/core/OnnxModel.hpp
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
    src/core/ColorTheme.cpp
    src/core/ColorTheme.hpp
    src/core/TempFiles.cpp
    src/core/TempFiles.hpp
    src/core/UstxParser.cpp
    src/core/UstxParser.hpp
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
# ONNX Runtime: headers only. The library is downloaded by the AutoPitch feature and dlopen'ed.
target_include_directories(utau_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/onnxruntime/include)
target_link_libraries(utau_core PUBLIC yaml-cpp::yaml-cpp ZLIB::ZLIB Iconv::Iconv ${CMAKE_DL_LIBS})

target_compile_options(utau_core PRIVATE
    -Wall -Wextra -Wpedantic
    $<$<NOT:$<CONFIG:Debug>>:-O2 -ffunction-sections -fdata-sections>
)

add_library(utau_audio STATIC
    src/audio/AudioPlayer.cpp
    src/audio/AudioPlayer.hpp
    src/audio/ClassicResamplers.cpp
    src/audio/CrossfadeTools.cpp
    src/audio/CrossfadeTools.hpp
    src/audio/DspUtils.hpp
    src/audio/NoteRenderQueue.cpp
    src/audio/NoteRenderQueue.hpp
    src/audio/RateConverter.cpp
    src/audio/RateConverter.hpp
    src/audio/Resampler.cpp
    src/audio/Resampler.hpp
    src/audio/ResamplerInternal.hpp
    src/audio/SynthEngine.cpp
    src/audio/SynthFallback.cpp
    src/audio/SynthInternal.hpp
    src/audio/SynthSchedule.cpp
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

# r8brain: header-only. SYSTEM keeps its warnings out of the build.
target_include_directories(utau_audio SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/r8brain)

target_link_libraries(utau_audio PUBLIC
    utau_core
    tainah_engine
    classic_engines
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
    resources/i18n.qrc
    resources/features.qrc
    src/ui/FeatureManager.cpp
    src/ui/FeatureManager.hpp
    src/ui/FeaturesDialog.cpp
    src/ui/FeaturesDialog.hpp
    src/ui/AutoPitchDialog.cpp
    src/ui/AutoPitchDialog.hpp
    src/ui/HarmonyDialog.cpp
    src/ui/HarmonyDialog.hpp
    src/ui/MainWindowFeatures.cpp
    src/ui/KnobWidget.cpp
    src/ui/KnobWidget.hpp
    src/ui/MinimapWidget.cpp
    src/ui/MinimapWidget.hpp
    src/ui/MainWindow.cpp
    src/ui/MainWindow.hpp
    src/ui/MainWindowLayers.cpp
    src/ui/Translator.cpp
    src/ui/Translator.hpp
    src/ui/ColorThemeEditor.cpp
    src/ui/ColorThemeEditor.hpp
    src/ui/MainWindowPlugins.cpp
    src/ui/MainWindowVoicebank.cpp
    src/ui/MainWindowProject.cpp
    src/ui/MainWindowSetup.cpp
    src/ui/OtoEditorWidget.cpp
    src/ui/OtoEditorWidget.hpp
    src/ui/PianoRollEnvelope.cpp
    src/ui/PianoRollInput.cpp
    src/ui/PianoRollPaint.cpp
    src/ui/PianoRollWidget.cpp
    src/ui/RenderProgressOverlay.cpp
    src/ui/RenderProgressOverlay.hpp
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
    Qt6::Network
    Qt6::OpenGL
    Qt6::OpenGLWidgets
    Qt6::Widgets
)


target_compile_options(utau-rt PRIVATE
    -Wall -Wextra -Wpedantic
    $<$<NOT:$<CONFIG:Debug>>:-O2 -ffunction-sections -fdata-sections>
)

if(APPLE)
    target_link_options(utau-rt PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Wl,-dead_strip>)
else()
    target_link_options(utau-rt PRIVATE
        $<$<NOT:$<CONFIG:Debug>>:-Wl,--gc-sections -Wl,-O1 -s>
    )
endif()

include(CTest)
if(BUILD_TESTING)
    foreach(suite Render Wavtool Pitch Ust)
        add_executable(utau_${suite}_tests tests/${suite}Tests.cpp)
        target_link_libraries(utau_${suite}_tests PRIVATE utau_audio)
        add_test(NAME ${suite}Tests COMMAND utau_${suite}_tests)
    endforeach()
endif()

# Optional development suites that depend on local voicebanks.
if(BUILD_TESTING AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/CoreTests.cpp)
    find_package(Qt6 REQUIRED COMPONENTS Test)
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
endif()

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
install(TARGETS utau-rt RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/LICENSE
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/utau-rt)
install(FILES ${yaml-cpp_SOURCE_DIR}/LICENSE
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/utau-rt/yaml-cpp)
install(FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/tainah/LICENSE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/tainah/NOTICE.md
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/utau-rt/tainah)
install(FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/classic/LICENSE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/classic/NOTICE.md
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/utau-rt/classic)
foreach(lib libpyin libgvps onnxruntime r8brain utauv)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/${lib}/LICENSE
        DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/utau-rt/${lib})
endforeach()
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/world/LICENSE.txt
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/utau-rt/world)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/wavtool-yawu/COPYING
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/utau-rt/wavtool-yawu)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/data/utau-rt.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/data/utau-rt.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
