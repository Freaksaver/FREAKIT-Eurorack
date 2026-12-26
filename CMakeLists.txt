# Copyright (C) 2026 Erica Synths
# SPDX-License-Identifier: GPL-3.0-only

cmake_minimum_required(VERSION 3.21)

# LXR V2 Eurorack drum module firmware (STM32F765VG, Cortex-M7).
#
# CMake modules and tools (toolchain file, MCU settings, output generation).
set(LXR_CMAKE_DIR "${CMAKE_CURRENT_LIST_DIR}/cmake")
if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${LXR_CMAKE_DIR}/arm-none-eabi.cmake")
endif()

option(FREAKIT_EURO_STANDARD "Build the six-voice, two-send Standard edition" OFF)
# Standard uses major.minor.patch.beta, independent of the earlier test series.
set(FREAKIT_STANDARD_VERSION 1.0.1.4)
if(FREAKIT_EURO_STANDARD)
    project(LXR_V2_STM32F765_Eurorack VERSION ${FREAKIT_STANDARD_VERSION}
        DESCRIPTION "FREAKIT Eurorack" LANGUAGES C CXX ASM)
    set(freakit_series "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${PROJECT_VERSION_PATCH}")
    set(freakit_beta ${PROJECT_VERSION_TWEAK})
    set(freakit_version "${freakit_series} Public Beta ${freakit_beta}")
    set(freakit_image_name LXRE_FREAKIT_Eurorack_${freakit_series}_Public_Beta_${freakit_beta})
    # Keep the complete, tested OPT5 configuration. The public name is independent.
    add_compile_definitions(FREAKIT_EURO_RAM=1 FREAKIT_EURO_STANDARD=1 FREAKIT_DUO_TEST=1 FREAKIT_FIXED_DJF=1
        FREAKIT_SAFE=3 FREAKIT_LAYOUT_TEST=2 FREAKIT_SAFE4=1 FREAKIT_CRS85=1
        FREAKIT_SAFE5=1 FREAKIT_OPT2=1 FREAKIT_OPT3=1 FREAKIT_OPT4=1 FREAKIT_OPT5=1)
else()
    project(LXR_V2_STM32F765_Eurorack
        # Beta series: the patch field is the beta number.
        VERSION 1.0.9
        DESCRIPTION "Freakit Firmware for the Erica Synths LXR Eurorack"
        LANGUAGES C CXX ASM
    )
    set(freakit_series "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}")
    set(freakit_beta ${PROJECT_VERSION_PATCH})
    set(freakit_version "${freakit_series} beta ${freakit_beta}")
    set(freakit_image_name LXRE_FREAKIT_Euro_${freakit_series}_beta_${freakit_beta})
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type (Debug or Release)" FORCE)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The audio engine has to run at -O3 to keep up in real time, even in Debug builds.
set(CMAKE_C_FLAGS_DEBUG     "-O3 -g3")
set(CMAKE_C_FLAGS_RELEASE   "-O3 -g0")
set(CMAKE_ASM_FLAGS_DEBUG   "-g3")
set(CMAKE_ASM_FLAGS_RELEASE "")

# The 16 KB ITCM can overflow at -O3 with newer GCC releases. Measured .itcm_text
# with Arm GNU 14.3.rel1: -O3 14392 B (fits), -O2 10920 B. If it stops fitting,
# configure with -DLXR_ITCM_OPT=-O2. See LXR_ITCM_SOURCES in Core/CMakeLists.txt.
set(LXR_ITCM_OPT "" CACHE STRING
    "Optimisation flag for translation units with IN_ITCM_RAM code (empty = same as the rest)")

set(LXR_BOOTLOADER_HEX "" CACHE FILEPATH "Prebuilt LXR Eurorack bootloader .hex for the full-flash image (optional)")
set(LXR_BOOTLOADER_DIR "" CACHE PATH "LXR bootloader source tree to build for the full-flash image (optional)")

include(${LXR_CMAKE_DIR}/stm32f765.cmake)
include(${LXR_CMAKE_DIR}/firmware_outputs.cmake)

# Board configuration headers (main.h, stm32f7xx_hal_conf.h, ...) and the
# code-generation flags of the original build. Needed by the HAL and middleware
# as well as by the application.
add_library(lxr_board_config INTERFACE)
target_include_directories(lxr_board_config INTERFACE Core/Inc)
target_compile_options(lxr_board_config INTERFACE
    $<$<COMPILE_LANGUAGE:C>:-ffast-math -freciprocal-math -mfp16-format=ieee -fomit-frame-pointer>
)

add_subdirectory(Drivers)
add_subdirectory(Middlewares)
set(LXR_STARTUP_KIT "" CACHE FILEPATH "Optional .snd kit loaded on power-up")
set(LXR_STARTUP_KIT_SLOT "0" CACHE STRING "Slot number shown for the embedded kit")
set(LXR_DEMO_KIT "" CACHE FILEPATH "Optional demo .snd available in SAVE/LOAD")
set(LXR_DEMO_SCENES "" CACHE FILEPATH "Scene bank .LPS for the embedded demo kit")
option(FREAKIT_CUSTOM_BUILD "Label this user-built firmware FREAKIT CUSTOM" OFF)
if(FREAKIT_EURO_STANDARD AND FREAKIT_CUSTOM_BUILD)
    message(FATAL_ERROR "Choose either Standard or Custom")
endif()
add_subdirectory(Core)

add_executable(${PROJECT_NAME})
target_link_libraries(${PROJECT_NAME} PRIVATE
    # Object libraries only contribute their objects to direct dependents,
    # so every one of them is listed here.
    stm32f7_hal
    fatfs
    ${LXR_APP_MODULES}
)

# Linked at 0x08008000, behind the 32 KB bootloader.
lxr_firmware_executable(${PROJECT_NAME} LINKER_SCRIPT ${CMAKE_CURRENT_SOURCE_DIR}/STM32F765VGTX_FLASH.ld)
lxr_add_firmware_outputs(${PROJECT_NAME} IMAGE_MAGIC LXRERIMG IMAGE_NAME ${freakit_image_name})


if(LXR_BOOTLOADER_DIR OR LXR_BOOTLOADER_HEX)
  message(FATAL_ERROR "Application only")
endif()
