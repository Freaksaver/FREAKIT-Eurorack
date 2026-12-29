cmake_minimum_required(VERSION 3.21)
project(lxr_editor_bridge LANGUAGES C CXX)
option(FREAKIT_EURO_STANDARD "Use the Eurorack Standard firmware profile" ON)
if(FREAKIT_EURO_STANDARD)
    add_compile_definitions(FREAKIT_EURO_STANDARD=1 FREAKIT_DUO_TEST=1 FREAKIT_FIXED_DJF=1
        FREAKIT_SAFE=3 FREAKIT_LAYOUT_TEST=2 FREAKIT_SAFE4=1 FREAKIT_CRS85=1
        FREAKIT_SAFE5=1 FREAKIT_OPT2=1 FREAKIT_OPT3=1 FREAKIT_OPT4=1 FREAKIT_OPT5=1)
    set(standard_swift_flags -D FREAKIT_EURO_STANDARD -Xcc -DFREAKIT_EURO_STANDARD=1)
endif()
add_subdirectory(../Renderer offline EXCLUDE_FROM_ALL)
get_filename_component(FW "${LXR_FIRMWARE_DIR}" ABSOLUTE)
include(KitMorph.cmake)
get_target_property(dsp_sources lxr_bd SOURCES)
list(REMOVE_ITEM dsp_sources render.c)
add_library(lxr_bridge STATIC Bridge.c ${dsp_sources})
set_target_properties(lxr_bridge PROPERTIES C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden)
foreach(prop INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS)
 get_target_property(value lxr_bd ${prop})
 set_property(TARGET lxr_bridge PROPERTY ${prop} "${value}")
endforeach()
target_include_directories(lxr_bridge PUBLIC "${FW}/Core/Inc" PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(lxr_bridge PRIVATE FREAKIT_DUCKING=1 LXR_MAC_RETURN_MIXER=1 LXR_HOST_INSTANCES=1)
set_property(TARGET lxr_bridge PROPERTY C_STANDARD 11)
target_compile_features(lxr_bridge PRIVATE cxx_std_20)
target_sources(lxr_bridge PRIVATE "${FW}/Core/Src/Preset/ComponentPreset.c" AvSampleHost.c Catalog.c Host.c Instance.c MidiRouting.c ReturnMixer.c DawOutput.c
 "${FW}/Core/Src/Performance/Scenes.c"
 "${FW}/Core/Src/Performance/Randomizer.c"
 "${FW}/Core/Src/Performance/Playback.c"
 "${FW}/Core/Src/Performance/OutputFx.c"
 "${FW}/Core/Src/Performance/Ducking.c"
 "${FW}/Core/Src/Soundengine/DSPAudio/ChannelRack.c"
 "${FW}/Core/Src/Soundengine/DSPAudio/AvSample.c"
 "${FW}/Core/Src/Soundengine/DSPAudio/AvWave.c"

 "${FW}/Core/Src/Soundengine/DSPAudio/TechnoKick/TechnoKick.cpp"
 "${FW}/Core/Src/Soundengine/DSPAudio/TechnoKick/TechnoKickCore.cpp"
 "${FW}/Core/Src/Soundengine/DSPAudio/ModularHat/ModularHat.cpp"
 "${FW}/Core/Src/Soundengine/DSPAudio/AvClap.cpp"
 "${FW}/Core/Src/Soundengine/DSPAudio/mixer.c"
 "${FW}/Core/Src/Soundengine/DSPAudio/modulationNode.c"
 "${FW}/Core/Src/Soundengine/MIDI/ParameterArray.c"
 "${FW}/Core/Src/Soundengine/ModMatrix_Processor.c"
 "${FW}/Core/Src/Soundengine/FxBus.c")
file(GLOB HOST_FX CONFIGURE_DEPENDS "${FW}/Core/Src/Soundengine/DSPAudio/FX/*.c" "${FW}/Core/Src/Soundengine/DSPAudio/FX/VerbTools/*.c")
target_sources(lxr_bridge PRIVATE ${HOST_FX})

target_sources(lxr_bridge PRIVATE "${FW}/Core/Src/menu/Cc2Text.c")

target_sources(lxr_bridge PRIVATE "${FW}/Core/Src/Parameters.c")

add_library(lxr_sequencer STATIC Sequencer.c)
set_property(TARGET lxr_sequencer PROPERTY C_STANDARD 11)
