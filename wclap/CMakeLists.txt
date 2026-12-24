cmake_minimum_required(VERSION 3.25)
project(helm-wclap VERSION 0.9.0 LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CIRCUIT_FORGE "${CMAKE_CURRENT_LIST_DIR}/../../circuit-forge" CACHE PATH "circuit-forge checkout")

set(CIRCUIT_FORGE_JUCE_DEFINITIONS
    JucePlugin_Name="Helm" JucePlugin_Desc="Helm" JucePlugin_Manufacturer="Matt Tytel"
    JucePlugin_VersionString="${PROJECT_VERSION}" JucePlugin_IsSynth=1 JucePlugin_WantsMidiInput=1
    JucePlugin_ProducesMidiOutput=0 JucePlugin_IsMidiEffect=0 JucePlugin_EditorRequiresKeyboardFocus=1)
include("${CIRCUIT_FORGE}/cmake/circuit-forge-juce.cmake")

set(ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
set(BUNDLE "${CMAKE_BINARY_DIR}/helm.wclap")

# The factory patches for both sides, as one file
file(GLOB_RECURSE PATCHES CONFIGURE_DEPENDS RELATIVE "${ROOT}/patches" "${ROOT}/patches/*.helm")
list(TRANSFORM PATCHES PREPEND "${ROOT}/patches/" OUTPUT_VARIABLE PATCH_PATHS)
list(JOIN PATCHES "\n" PATCH_LIST)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/patches.txt" CONTENT "${PATCH_LIST}\n")
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/patches.zip"
    COMMAND ${CMAKE_COMMAND} -E tar cf "${CMAKE_CURRENT_BINARY_DIR}/patches.zip" --format=zip --mtime=2020-01-01 --files-from=${CMAKE_CURRENT_BINARY_DIR}/patches.txt
    WORKING_DIRECTORY "${ROOT}/patches" DEPENDS ${PATCH_PATHS} "${CMAKE_CURRENT_BINARY_DIR}/patches.txt" VERBATIM)
circuit_forge_binary_data(FACTORY_PATCHES FactoryPatches "${CMAKE_CURRENT_BINARY_DIR}/patches.zip")

file(GLOB ENGINE "${ROOT}/mopo/src/*.cpp" "${ROOT}/src/synthesis/*.cpp")
add_library(helm_engine OBJECT ${ENGINE} ${FACTORY_PATCHES} "${ROOT}/src/common/helm_common.cpp" "${ROOT}/src/common/load_save.cpp"
    "${ROOT}/src/common/midi_manager.cpp" "${ROOT}/src/common/synth_base.cpp" "${ROOT}/src/plugin/helm_plugin.cpp")
target_include_directories(helm_engine PUBLIC "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_LIST_DIR}/shim" "${CMAKE_CURRENT_BINARY_DIR}/generated" "${ROOT}/mopo/src" "${ROOT}/src/common" "${ROOT}/src/synthesis"
    "${ROOT}/src/plugin" "${ROOT}/src/editor_components" "${ROOT}/src/editor_sections" "${ROOT}/src/look_and_feel")
target_compile_definitions(helm_engine PUBLIC $<IF:$<STREQUAL:${CIRCUIT_FORGE_VARIANT},editor>,HEADLESS=0,HEADLESS=1>)
target_compile_options(helm_engine PUBLIC -w -fwrapv) # the oscillators' phases are integers that overflow
target_link_libraries(helm_engine PUBLIC circuit_forge_juce)

if(CIRCUIT_FORGE_VARIANT STREQUAL "editor")
    circuit_forge_opengl(helm_engine)

    file(GLOB IMAGES "${ROOT}/images/modulation_*.png")
    circuit_forge_binary_data(BINARY_DATA BinaryData
        "${ROOT}/fonts/DroidSansMono.ttf" "${ROOT}/fonts/Roboto-Light.ttf" "${ROOT}/fonts/Roboto-Regular.ttf" ${IMAGES}
        "${ROOT}/images/helm_icon_32_2x.png" "${ROOT}/images/helm_icon_128_1x.png" "${ROOT}/images/helm_icon_128_2x.png"
        "${ROOT}/images/helm_icon_256_1x.png" "${ROOT}/images/helm_icon_256_2x.png")
    target_sources(helm_engine PRIVATE ${BINARY_DATA})

    # Without what talks to the original's server (the page that asks for money, the check for updates) and what its project leaves out
    file(GLOB INTERFACE "${ROOT}/src/editor_components/*.cpp" "${ROOT}/src/editor_sections/*.cpp" "${ROOT}/src/look_and_feel/*.cpp")
    list(FILTER INTERFACE EXCLUDE REGEX "contribute_section|update_check_section|formant_response|formant_tuner")
    add_executable(helm_editor editor.cpp ${INTERFACE} "${ROOT}/src/plugin/helm_editor.cpp" "${ROOT}/src/common/synth_gui_interface.cpp"
        "${ROOT}/src/common/file_list_box_model.cpp" "${ROOT}/src/common/border_bounds_constrainer.cpp")
    target_link_libraries(helm_editor PRIVATE helm_engine)
    circuit_forge_editor(helm_editor BUNDLE "${BUNDLE}" PAGE "${CMAKE_CURRENT_LIST_DIR}/index.html")
else()
    add_executable(helm_module module.cpp "${CIRCUIT_FORGE}/modules/wclap_juce/plugin.cpp")
    target_link_libraries(helm_module PRIVATE helm_engine)
    circuit_forge_module(helm_module BUNDLE "${BUNDLE}")
    add_custom_command(TARGET helm_module POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy "${ROOT}/COPYING" "${BUNDLE}" VERBATIM)
endif()
