# Copyright (C) 2026 Erica Synths
# SPDX-License-Identifier: GPL-3.0-only

include_guard(GLOBAL)

set(LXR_CMAKE_TOOLS_DIR "${CMAKE_CURRENT_LIST_DIR}/tools")

find_package(Python3 COMPONENTS Interpreter QUIET)
set(LXR_GENERATE_LISTING OFF CACHE BOOL "Also write a disassembly listing (.list) after each build")
# Base name of the files a firmware target produces (OUTPUT_NAME or the target name).
function(lxr_firmware_basename target out_var)
    get_target_property(name ${target} OUTPUT_NAME)
    if(NOT name)
        set(name ${target})
    endif()
    set(${out_var} ${name} PARENT_SCOPE)
endfunction()

# lxr_firmware_executable(<target> LINKER_SCRIPT <file>)
#
# Links <target> with the given linker script and writes a .map file next to it.
function(lxr_firmware_executable target)
    cmake_parse_arguments(ARG "" "LINKER_SCRIPT" "" ${ARGN})
    lxr_firmware_basename(${target} name)

    target_link_options(${target} PRIVATE
        -T${ARG_LINKER_SCRIPT}
        -Wl,-Map=$<TARGET_FILE_DIR:${target}>/${name}.map
    )
    set_target_properties(${target} PROPERTIES
        LINK_DEPENDS ${ARG_LINKER_SCRIPT}
        ADDITIONAL_CLEAN_FILES ${name}.map
    )
endfunction()

# lxr_add_firmware_outputs(<target> [IMAGE_MAGIC <8 chars> IMAGE_NAME <basename>])
#
# Writes <name>.hex, <name>.bin and prints the section sizes. With IMAGE_MAGIC and
# Python 3 available it also wraps the .bin into the bootloader's SD-card update
# image <IMAGE_NAME>.img (see tools/mkimage.py for the format).
function(lxr_add_firmware_outputs target)
    cmake_parse_arguments(ARG "" "IMAGE_MAGIC;IMAGE_NAME" "" ${ARGN})
    lxr_firmware_basename(${target} name)

    set(out_dir $<TARGET_FILE_DIR:${target}>)
    set(hex ${out_dir}/${name}.hex)
    set(bin ${out_dir}/${name}.bin)

    set(commands
        COMMAND ${CMAKE_OBJCOPY} -O ihex $<TARGET_FILE:${target}> ${hex}
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${target}> ${bin}
        COMMAND ${CMAKE_SIZE} $<TARGET_FILE:${target}>
    )
    set(byproducts ${name}.hex ${name}.bin)

    if(LXR_GENERATE_LISTING)
        list(APPEND commands
            COMMAND ${CMAKE_COMMAND} -DOBJDUMP=${CMAKE_OBJDUMP} -DELF=$<TARGET_FILE:${target}>
                    -DOUT=${out_dir}/${name}.list -P ${LXR_CMAKE_TOOLS_DIR}/listing.cmake
        )
        list(APPEND byproducts ${name}.list)
    endif()

    if(ARG_IMAGE_MAGIC AND ARG_IMAGE_NAME)
        if(Python3_EXECUTABLE)
            list(APPEND commands
                COMMAND ${Python3_EXECUTABLE} ${LXR_CMAKE_TOOLS_DIR}/mkimage.py
                        --magic ${ARG_IMAGE_MAGIC} ${bin} ${out_dir}/${ARG_IMAGE_NAME}.img
            )
            list(APPEND byproducts ${ARG_IMAGE_NAME}.img)
        else()
            message(WARNING "Python 3 not found: the SD-card update image (${ARG_IMAGE_NAME}.img) will not be generated.")
        endif()
    endif()

    add_custom_command(TARGET ${target} POST_BUILD
        ${commands}
        BYPRODUCTS ${byproducts}
        COMMENT "Generating firmware outputs for ${name}"
        VERBATIM
    )
endfunction()
