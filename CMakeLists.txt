cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_CURRENT_BINARY_DIR)
    message(FATAL_ERROR "Use a separate build directory, for example cmake -S . -B build")
endif()

# Use the GCC driver directly to preserve release compile and link order.
project(hp15c_native_release LANGUAGES NONE)

find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
set(HP15C_ARM_PREFIX "arm-none-eabi-" CACHE STRING "ARM GCC tool prefix")
find_program(ARM_GCC NAMES "${HP15C_ARM_PREFIX}gcc" REQUIRED)
find_program(ARM_OBJCOPY NAMES "${HP15C_ARM_PREFIX}objcopy" REQUIRED)
option(HP15C_CE_EXPERIMENTAL_PLL "Enable the CE Auto PLL boost" ON)

set(HP15C_FIRMWARE_VERSION 2026-11-29)
if(NOT DEFINED HP15C_RELEASE_OUTPUT_DIR)
    set(HP15C_RELEASE_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/release")
endif()
set(engine_sources
    src/runtime/runtime.c src/display/display.c
    src/runtime/runtime34.c src/display/display34.c)
set(math_sources
    src/math/core.c src/math/matrix.c src/math/numerics.c
    src/math/decimal34.c src/math/decimal34_transcend.c)
set(board_headers
    src/runtime/runtime.h src/runtime/precision.h src/runtime/engine_names.h
    src/runtime/runtime_wide.inc src/runtime/frontend.inc src/board/progress.h
    src/math/decimal34.h src/math/decimal_arithmetic.inc src/math/decimal34_numerics.inc
    src/math/core.h src/math/matrix.h src/math/complex_power_precise.inc src/math/numerics.h
    src/display/le_lcd_hw.h src/display/le_lcd.h src/display/le_display_policy.h
    src/keyboard/le_keyboard_scan.h src/keyboard/le_keyboard_profile.h)
function(add_release_image board)
    set(driver src/display/le_lcd_hw.c)
    set(headers ${board_headers})
    set(linker src/board/firmware.ld)
    set(arch -mcpu=arm7tdmi -mthumb -mthumb-interwork)
    set(objcopy_options --gap-fill=0xff --pad-to=0x00120000)
    set(sealer tools/seal_board.py)
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/board-le")
    if(board STREQUAL "CE")
        set(linker src/board/ce_firmware.ld)
        set(arch -mcpu=cortex-m4 -mthumb -mfloat-abi=soft -DHP15C_BOARD_CE)
        if(HP15C_CE_EXPERIMENTAL_PLL)
            list(APPEND arch -DHP15C_CE_EXPERIMENTAL_PLL)
        endif()
        set(objcopy_options)
        set(sealer tools/seal_ce.py)
        set(dir "${CMAKE_CURRENT_BINARY_DIR}/board-ce")
        set(driver src/board/ce_board.c)
        list(APPEND headers src/board/ce_board.h)
    endif()
    set(sources ${engine_sources} src/board/board.c src/board/board_start.S ${driver}
        src/keyboard/le_keyboard_scan.c src/keyboard/le_keyboard_profile.c ${math_sources})
    set(image "${HP15C_RELEASE_OUTPUT_DIR}/HP15C_${board}_${HP15C_FIRMWARE_VERSION}.bin")
    set(elf "${dir}/clean-board.elf")
    add_custom_command(OUTPUT "${elf}"
        BYPRODUCTS "${dir}/clean-board.map"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}"
        COMMAND "${ARM_GCC}" ${arch}
            -Os -Wall -Wextra -Werror -ffreestanding -ffunction-sections -fdata-sections
            -fno-inline-functions -fstack-usage -fno-strict-aliasing
            -DMATRIX_KEYPAD_PROBE -DFEASIBILITY_ARM "-DFC_FIRMWARE_VERSION=\"${HP15C_FIRMWARE_VERSION}\""
            -Isrc/board -Isrc/runtime -Isrc/math -Isrc/keyboard
            -Os -flto -fno-inline-functions-called-once
            -DLE_KEYBOARD_RUNTIME_PROFILE -DFEASIBILITY_BOARD -Isrc/display
            -nostdlib "-Wl,--gc-sections,-T,${linker}"
            "-Wl,--wrap=memcpy,--wrap=memset,-Map,${dir}/clean-board.map"
            ${sources} -lgcc -o "${elf}"
        DEPENDS ${sources} ${headers} ${linker} CMakeLists.txt
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        VERBATIM)
    add_custom_command(OUTPUT "${image}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${HP15C_RELEASE_OUTPUT_DIR}"
        COMMAND "${ARM_OBJCOPY}" -O binary ${objcopy_options} "${elf}" "${image}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/${sealer}" "${image}"
        DEPENDS "${elf}" ${sealer}
        VERBATIM)
    set(images ${images} "${image}" PARENT_SCOPE)
endfunction()

add_release_image(LE)
add_release_image(CE)
add_custom_target(release-images ALL DEPENDS ${images})

if(NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    set(HP15C_FIRMWARE_VERSION "${HP15C_FIRMWARE_VERSION}" PARENT_SCOPE)
    set(HP15C_ARM_PREFIX "${HP15C_ARM_PREFIX}" PARENT_SCOPE)
endif()
