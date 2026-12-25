# SECTOR 3060 — MPC 3060 (12-bit drum sampler, CLASSIC SEQ, NAM, Ableton, LIBRARY)
#               merged with the SECTOR-9 engine (legacy disk sampler, all its pages)
# VST3 + Standalone on Windows. WebView2 UI; all CSS/JS are inlined into
# Source/ui/public/index.html (webview-008/011).

set(NEEDS_WEBVIEW2 FALSE)
set(NEEDS_WEB_BROWSER FALSE)

if(WIN32)
    set(PLUGIN_FORMATS VST3 Standalone)
    set(NEEDS_WEBVIEW2 TRUE)
elseif(APPLE)
    set(PLUGIN_FORMATS VST3 AU Standalone)
elseif(UNIX)
    set(PLUGIN_FORMATS VST3 LV2 Standalone)
    set(NEEDS_WEB_BROWSER TRUE)
else()
    message(FATAL_ERROR "Unsupported platform")
endif()

# ============================================
# BINARY DATA (Web UI)
# ============================================
juce_add_binary_data(SECTOR3060_WebUI
    SOURCES
        Source/ui/public/index.html
        Source/ui/public/pop.html
)

# SECTOR-9 engine fonts (SIL OFL 1.1, texts in Assets/s9fonts)
juce_add_binary_data(SECTOR3060_S9Data
    HEADER_NAME S9BinaryData.h
    NAMESPACE S9BinaryData
    SOURCES
        Assets/s9fonts/ChakraPetch-Bold.ttf
        Assets/s9fonts/ChakraPetch-SemiBold.ttf
        Assets/s9fonts/VT323-Regular.ttf
)

# ============================================
# VENDORED NAM CORE (MIT)
# ============================================
set(NAM_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../_tools/NeuralAmpModelerCore")

if(NOT EXISTS "${NAM_ROOT}/NAM/get_dsp.cpp")
    message(FATAL_ERROR "NeuralAmpModelerCore not found at ${NAM_ROOT}.")
endif()

file(GLOB MPC_NAM_CORE_SOURCES CONFIGURE_DEPENDS
    "${NAM_ROOT}/NAM/*.cpp"
    "${NAM_ROOT}/NAM/wavenet/*.cpp"
)

# Object library, not a static library: the architecture parsers register
# themselves through static initialisers, and the linker would otherwise drop
# those objects. They are attached directly to every format wrapper below.
add_library(SECTOR3060NamCore OBJECT ${MPC_NAM_CORE_SOURCES})

target_include_directories(SECTOR3060NamCore
    PUBLIC
        "${NAM_ROOT}"
        "${NAM_ROOT}/Dependencies/eigen"
        "${NAM_ROOT}/Dependencies/nlohmann"
)

target_compile_features(SECTOR3060NamCore PUBLIC cxx_std_20)
set_target_properties(SECTOR3060NamCore PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_compile_definitions(SECTOR3060NamCore
    PUBLIC
        NAM_ENABLE_A2_FAST=1
        _USE_MATH_DEFINES=1
        NOMINMAX
        WIN32_LEAN_AND_MEAN
)

# Eigen + NAM are third-party and not warning-clean under JUCE's strict flags.
if(MSVC)
    target_compile_options(SECTOR3060NamCore PRIVATE /W0)
else()
    target_compile_options(SECTOR3060NamCore PRIVATE -w)
endif()

# ============================================
# PLUGIN DEFINITION
# ============================================
juce_add_plugin(SECTOR3060
    COMPANY_NAME "NutsoSix"
    PLUGIN_MANUFACTURER_CODE Nfld
    PLUGIN_CODE S306
    FORMATS ${PLUGIN_FORMATS}
    PRODUCT_NAME "SECTOR 3060"
    VERSION 2.0.0
    DESCRIPTION "SECTOR 3060 - MPC 3060 drum sampler and sequencer merged with the SECTOR-9 legacy disk sampler engine"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    NEEDS_WEBVIEW2 ${NEEDS_WEBVIEW2}
    NEEDS_WEB_BROWSER ${NEEDS_WEB_BROWSER}
    VST3_CATEGORIES Instrument
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Assets/icon-256.png"
    ICON_SMALL "${CMAKE_CURRENT_SOURCE_DIR}/Assets/icon-32.png"
)

target_sources(SECTOR3060
    PRIVATE
        Source/PluginProcessor.cpp
        Source/PluginProcessorSeq.cpp
        Source/PluginEditor.cpp
        Source/PopWindow.cpp
        Source/PluginProcessorLibrary.cpp
        Source/PluginProcessorS9.cpp
        Source/PluginProcessorS9Face.cpp
        Source/PluginProcessorOnePad.cpp
        Source/S9Host.cpp
        Source/RefSysWindow.cpp
        Source/LiveImage.cpp
        Source/S9/S9Processor.cpp
        Source/S9/S9Editor.cpp
        Source/S9/Machines.cpp
        Source/S9/Chop.cpp
        Source/S9/Stretch.cpp
        Source/disk/DiskImage.cpp
        Source/dsp/nam/NamChain.cpp
        Source/dsp/nam/NamEngine.cpp
        Source/dsp/nam/NamLoader.cpp
)

target_include_directories(SECTOR3060
    PRIVATE
        Source
        "${NAM_ROOT}"
        "${NAM_ROOT}/Dependencies/eigen"
        "${NAM_ROOT}/Dependencies/nlohmann"
)

target_compile_features(SECTOR3060 PRIVATE cxx_std_20)
target_compile_definitions(SECTOR3060 PRIVATE NAM_ENABLE_A2_FAST=1)

# Attach the NAM object files to every format wrapper. They must be direct
# inputs of the final binary so the architecture registrations survive.
foreach(plugin_format IN LISTS PLUGIN_FORMATS)
    if(TARGET SECTOR3060_${plugin_format})
        target_sources(SECTOR3060_${plugin_format} PRIVATE
            $<TARGET_OBJECTS:SECTOR3060NamCore>)
    endif()
endforeach()

target_link_libraries(SECTOR3060
    PRIVATE
        SECTOR3060_WebUI
        SECTOR3060_S9Data
        juce::juce_audio_basics
        juce::juce_audio_devices
        juce::juce_audio_formats
        juce::juce_audio_plugin_client
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_core
        juce::juce_cryptography
        juce::juce_data_structures
        juce::juce_dsp
        juce::juce_events
        juce::juce_graphics
        juce::juce_gui_basics
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)

target_compile_definitions(SECTOR3060
    PUBLIC
        JUCE_WEB_BROWSER=1
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_USE_CURL=0
        JUCE_ASIO=1
        _USE_MATH_DEFINES=1
        NOMINMAX
        WIN32_LEAN_AND_MEAN
)

if(WIN32)
    target_compile_definitions(SECTOR3060 PUBLIC JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1)
endif()

# ============================================
# HEADLESS TESTS
# ============================================
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/SECTOR3060Tests.cpp")
    juce_add_console_app(SECTOR3060Tests PRODUCT_NAME "SECTOR3060Tests")
    target_sources(SECTOR3060Tests PRIVATE Tests/SECTOR3060Tests.cpp Source/disk/DiskImage.cpp)
    target_include_directories(SECTOR3060Tests PRIVATE Source)
    target_link_libraries(SECTOR3060Tests
        PRIVATE
            juce::juce_audio_basics
            juce::juce_audio_processors
            juce::juce_core
            juce::juce_data_structures
            juce::juce_dsp
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags
    )

    # The framework enables JUCE_USE_WIN_WEBVIEW2 globally on Windows, but only
    # plugin targets get the WebView2 include path from NEEDS_WEBVIEW2. Add it
    # for the headless test target so juce_gui_extra compiles.
    if(WIN32)
        file(GLOB _mpc_wv2_includes
            "$ENV{LOCALAPPDATA}/PackageManagement/NuGet/Packages/Microsoft.Web.WebView2.*/build/native/include")
        list(SORT _mpc_wv2_includes)
        if(_mpc_wv2_includes)
            list(GET _mpc_wv2_includes -1 _mpc_wv2_latest)
            target_include_directories(SECTOR3060Tests PRIVATE "${_mpc_wv2_latest}")
        endif()
    endif()
endif()

# ============================================
# NAM SMOKE TEST (real inference, headless)
# ============================================
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/SECTOR3060NamSmoke.cpp")
    juce_add_console_app(SECTOR3060NamSmoke PRODUCT_NAME "SECTOR3060NamSmoke")
    target_sources(SECTOR3060NamSmoke PRIVATE
        Tests/SECTOR3060NamSmoke.cpp
        Source/dsp/nam/NamChain.cpp
        Source/dsp/nam/NamEngine.cpp
        Source/dsp/nam/NamLoader.cpp
        $<TARGET_OBJECTS:SECTOR3060NamCore>
    )
    target_include_directories(SECTOR3060NamSmoke PRIVATE
        Source
        "${NAM_ROOT}"
        "${NAM_ROOT}/Dependencies/eigen"
        "${NAM_ROOT}/Dependencies/nlohmann"
    )
    target_compile_features(SECTOR3060NamSmoke PRIVATE cxx_std_20)
    target_compile_definitions(SECTOR3060NamSmoke PRIVATE
        NAM_ENABLE_A2_FAST=1
        _USE_MATH_DEFINES=1
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )
    target_link_libraries(SECTOR3060NamSmoke
        PRIVATE
            juce::juce_core
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags
    )
endif()

# ============================================
# CLASSIC SEQ SMOKE TEST (v1.5.0): the real processor with a fake transport
# ============================================
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/SECTOR3060SeqSmoke.cpp")
    juce_add_console_app(SECTOR3060SeqSmoke PRODUCT_NAME "SECTOR3060SeqSmoke")
    target_sources(SECTOR3060SeqSmoke PRIVATE
        Tests/SECTOR3060SeqSmoke.cpp
        $<TARGET_OBJECTS:SECTOR3060NamCore>)
    target_include_directories(SECTOR3060SeqSmoke PRIVATE
        Source
        "${NAM_ROOT}"
        "${NAM_ROOT}/Dependencies/eigen"
        "${NAM_ROOT}/Dependencies/nlohmann")
    target_compile_features(SECTOR3060SeqSmoke PRIVATE cxx_std_20)
    # The JUCE module code lives in the plugin's shared-code library; borrow its
    # include paths and definitions instead of compiling the modules again.
    target_include_directories(SECTOR3060SeqSmoke PRIVATE $<TARGET_PROPERTY:SECTOR3060,INCLUDE_DIRECTORIES>)
    target_compile_definitions(SECTOR3060SeqSmoke PRIVATE $<TARGET_PROPERTY:SECTOR3060,COMPILE_DEFINITIONS>)
    target_link_libraries(SECTOR3060SeqSmoke PRIVATE SECTOR3060)
endif()

# Turns every panel control on the real processor and fails when one does nothing.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/SECTOR3060Controls.cpp")
    juce_add_console_app(SECTOR3060Controls PRODUCT_NAME "SECTOR3060Controls")
    target_sources(SECTOR3060Controls PRIVATE
        Tests/SECTOR3060Controls.cpp
        $<TARGET_OBJECTS:SECTOR3060NamCore>)
    target_include_directories(SECTOR3060Controls PRIVATE
        Source
        "${NAM_ROOT}"
        "${NAM_ROOT}/Dependencies/eigen"
        "${NAM_ROOT}/Dependencies/nlohmann")
    target_compile_features(SECTOR3060Controls PRIVATE cxx_std_20)
    # The JUCE module code lives in the plugin's shared-code library; borrow its
    # include paths and definitions instead of compiling the modules again.
    target_include_directories(SECTOR3060Controls PRIVATE $<TARGET_PROPERTY:SECTOR3060,INCLUDE_DIRECTORIES>)
    target_compile_definitions(SECTOR3060Controls PRIVATE $<TARGET_PROPERTY:SECTOR3060,COMPILE_DEFINITIONS>)
    target_link_libraries(SECTOR3060Controls PRIVATE SECTOR3060)
    target_compile_definitions(SECTOR3060Controls PRIVATE "CONTROLS_NAM_DIR=\"${NAM_ROOT}/example_models\"")
endif()

if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/SECTOR3060UiHost.cpp")
    # the real editor in a plain window, driven by Tests/ui_files_test.mjs
    juce_add_console_app(SECTOR3060UiHost PRODUCT_NAME "SECTOR3060UiHost" NEEDS_WEBVIEW2 TRUE)
    target_sources(SECTOR3060UiHost PRIVATE Tests/SECTOR3060UiHost.cpp $<TARGET_OBJECTS:SECTOR3060NamCore>)
    target_compile_features(SECTOR3060UiHost PRIVATE cxx_std_20)
    target_include_directories(SECTOR3060UiHost PRIVATE $<TARGET_PROPERTY:SECTOR3060,INCLUDE_DIRECTORIES>)
    target_compile_definitions(SECTOR3060UiHost PRIVATE $<TARGET_PROPERTY:SECTOR3060,COMPILE_DEFINITIONS>)
    target_link_libraries(SECTOR3060UiHost PRIVATE SECTOR3060)
endif()

# Fine velocity in the VST3 (Source/midi2).
include("${CMAKE_CURRENT_SOURCE_DIR}/Source/midi2/Midi2.cmake")
notedetail_enable(SECTOR3060 VELOCITY_ONLY)
if(TARGET SECTOR3060Tests AND WIN32)
    notedetail_add_test(SECTOR3060Vst3NoteTest)
endif()
