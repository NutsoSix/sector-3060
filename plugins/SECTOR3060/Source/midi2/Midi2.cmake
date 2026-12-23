# notedetail_enable(<plugin target> [VELOCITY_ONLY]): fine velocity in the VST3 and, without
# VELOCITY_ONLY, per-note expression. notedetail_add_test(<name>): Vst3NoteTest.cpp.
#
# JUCE's VST3 wrapper rounds note velocity to 7 bits and drops note expression. The wrapper
# (and nothing else) finds a header of the same name first, which includes JUCE's and then
# swaps in the conversion of Vst3NoteDetail.h. JUCE itself is not modified.
set(NOTEDETAIL_DIR "${CMAKE_CURRENT_LIST_DIR}")

function(notedetail_find_sdk)
    get_target_property(_dirs juce::juce_audio_plugin_client INTERFACE_INCLUDE_DIRECTORIES)
    foreach(_d IN LISTS _dirs)
        if(EXISTS "${_d}/juce_audio_processors_headless/format_types/juce_VST3Common.h")
            set(NOTEDETAIL_JUCE_COMMON "${_d}/juce_audio_processors_headless/format_types/juce_VST3Common.h" PARENT_SCOPE)
            set(_sdk "${_d}/juce_audio_processors_headless/format_types/VST3_SDK" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    message(FATAL_ERROR "notedetail: juce_VST3Common.h not found; needs JUCE 9")
endfunction()

function(notedetail_enable target)
    if(NOT TARGET ${target}_VST3)
        return()
    endif()
    notedetail_find_sdk()
    set(_out "${CMAKE_CURRENT_BINARY_DIR}/${target}_notedetail")
    configure_file("${NOTEDETAIL_DIR}/juce_VST3Common.h.in"
                   "${_out}/juce_audio_processors_headless/format_types/juce_VST3Common.h" @ONLY)
    target_include_directories(${target}_VST3 BEFORE PRIVATE "${_out}")
    if("VELOCITY_ONLY" IN_LIST ARGN)
        return()
    endif()
    target_sources(${target} PRIVATE "${NOTEDETAIL_DIR}/NoteExpression.cpp")
    set_source_files_properties("${NOTEDETAIL_DIR}/NoteExpression.cpp" PROPERTIES INCLUDE_DIRECTORIES "${_sdk}")
    target_compile_definitions(${target} PRIVATE NOTEDETAIL_VST3=1)
endfunction()

# Loads a built .vst3 through the VST3 interfaces, the way a DAW does.
function(notedetail_add_test name)
    notedetail_find_sdk()
    add_executable(${name} "${NOTEDETAIL_DIR}/Vst3NoteTest.cpp"
        ${_sdk}/public.sdk/source/vst/hosting/hostclasses.cpp
        ${_sdk}/public.sdk/source/vst/hosting/pluginterfacesupport.cpp
        ${_sdk}/public.sdk/source/vst/utility/stringconvert.cpp
        ${_sdk}/public.sdk/source/common/commonstringconvert.cpp
        ${_sdk}/public.sdk/source/vst/vstinitiids.cpp
        ${_sdk}/pluginterfaces/base/funknown.cpp
        ${_sdk}/pluginterfaces/base/coreiids.cpp
        ${_sdk}/pluginterfaces/base/ustring.cpp)
    target_include_directories(${name} PRIVATE ${_sdk})
    target_compile_features(${name} PRIVATE cxx_std_17)
    target_compile_definitions(${name} PRIVATE NOMINMAX $<IF:$<CONFIG:Debug>,DEVELOPMENT=1,RELEASE=1>)
endfunction()
