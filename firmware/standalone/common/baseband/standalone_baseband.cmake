# Reusable CMake helper for building firmware-independent standalone Cortex-M4
# baseband images (.ppbb). Works both inside the Mayhem tree and out-of-tree
# with MAYHEM_ROOT pointing to a Mayhem checkout.
#
# Usage:
#   include("${MAYHEM_ROOT}/firmware/standalone/common/baseband/standalone_baseband.cmake")
#   add_standalone_baseband(my_bb
#       OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/my_bb.ppbb"
#       SOURCES my_bb.cpp
#       INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}"
#       [FLASH_SIZE 40k]
#       [RAM_SIZE 56k]
#   )

get_filename_component(_STANDALONE_BASEBAND_SDK_DIR "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)

function(add_standalone_baseband target_name)
    cmake_parse_arguments(SB "" "OUTPUT;FLASH_SIZE;RAM_SIZE" "SOURCES;INCLUDES;DEFINES" ${ARGN})

    if(NOT SB_OUTPUT)
        set(SB_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${target_name}.ppbb")
    endif()
    if(NOT SB_FLASH_SIZE)
        set(SB_FLASH_SIZE "40k")
    endif()
    if(NOT SB_RAM_SIZE)
        set(SB_RAM_SIZE "56k")
    endif()

    set(_sb_dir "${_STANDALONE_BASEBAND_SDK_DIR}")
    get_filename_component(_fw_dir "${_sb_dir}/../../.." ABSOLUTE)
    set(_common "${_fw_dir}/common")
    set(_baseband "${_fw_dir}/baseband")
    set(_chibios "${_fw_dir}/chibios")
    set(_chibios_pp "${_fw_dir}/chibios-portapack")

    set(_c_sources
        "${_chibios}/os/ports/GCC/ARMCMx/crt0.c"
        "${_sb_dir}/standalone_baseband_vectors.c"
        "${_chibios}/os/ports/GCC/ARMCMx/chcore.c"
        "${_chibios}/os/ports/GCC/ARMCMx/chcore_v7m.c"
        "${_chibios}/os/ports/common/ARMCMx/nvic.c"
        "${_chibios}/os/kernel/src/chsys.c"
        "${_chibios}/os/kernel/src/chdebug.c"
        "${_chibios}/os/kernel/src/chlists.c"
        "${_chibios}/os/kernel/src/chvt.c"
        "${_chibios}/os/kernel/src/chschd.c"
        "${_chibios}/os/kernel/src/chthreads.c"
        "${_chibios}/os/kernel/src/chdynamic.c"
        "${_chibios}/os/kernel/src/chregistry.c"
        "${_chibios}/os/kernel/src/chsem.c"
        "${_chibios}/os/kernel/src/chmtx.c"
        "${_chibios}/os/kernel/src/chcond.c"
        "${_chibios}/os/kernel/src/chevents.c"
        "${_chibios}/os/kernel/src/chmsg.c"
        "${_chibios}/os/kernel/src/chmboxes.c"
        "${_chibios}/os/kernel/src/chqueues.c"
        "${_chibios}/os/kernel/src/chmemcore.c"
        "${_chibios}/os/kernel/src/chheap.c"
        "${_chibios}/os/kernel/src/chmempools.c"
        "${_chibios}/os/hal/src/hal.c"
        "${_chibios}/os/hal/src/pal.c"
        "${_chibios_pp}/boards/PORTAPACK_BASEBAND/board.c"
        "${_chibios_pp}/os/hal/platforms/LPC43xx_M4/hal_lld.c"
        "${_chibios_pp}/os/hal/platforms/LPC43xx/pal_lld.c"
        "${_chibios_pp}/os/hal/platforms/LPC43xx/lpc43xx.c"
    )

    set(_cpp_sources
        "${_sb_dir}/standalone_baseband_runtime.cpp"
        "${_common}/baseband_sgpio.cpp"
        "${_common}/gpdma.cpp"
        "${_common}/thread_wait.cpp"
        "${_common}/chibios_cpp.cpp"
        "${_common}/gcc.cpp"
        "${_common}/utility.cpp"
        ${SB_SOURCES}
    )

    set(_elf "${target_name}.elf")
    add_executable(${_elf} ${_c_sources} ${_cpp_sources})
    set_target_properties(${_elf} PROPERTIES
        SUFFIX ""
        LINK_DEPENDS "${_sb_dir}/standalone_baseband.ld"
    )

    target_include_directories(${_elf} PRIVATE
        "${_sb_dir}"
        "${_common}"
        "${_baseband}"
        "${_chibios}/os/ports/common/ARMCMx/CMSIS/include"
        "${_chibios}/os/ports/common/ARMCMx"
        "${_chibios}/os/ports/GCC/ARMCMx"
        "${_chibios_pp}/os/ports/GCC/ARMCMx/LPC43xx_M4"
        "${_chibios}/os/kernel/include"
        "${_chibios}/os/hal/include"
        "${_chibios_pp}/os/hal/platforms/LPC43xx_M4"
        "${_chibios_pp}/os/hal/platforms/LPC43xx"
        "${_chibios_pp}/boards/PORTAPACK_BASEBAND"
        ${SB_INCLUDES}
    )

    target_compile_definitions(${_elf} PRIVATE
        LPC43XX
        LPC43XX_M4
        __NEWLIB__
        TOOLCHAIN_GCC
        TOOLCHAIN_GCC_ARM
        CORTEX_USE_FPU=TRUE
        THUMB
        THUMB_PRESENT
        THUMB_NO_INTERWORKING
        ${SB_DEFINES}
    )

    set(_common_flags
        -mcpu=cortex-m4
        -mthumb
        -mno-thumb-interwork
        -mfloat-abi=hard
        -mfpu=fpv4-sp-d16
        -fsingle-precision-constant
        -O3
        -ffunction-sections
        -fdata-sections
        -fno-common
        -fno-math-errno
        --specs=nano.specs
    )

    target_compile_options(${_elf} PRIVATE
        ${_common_flags}
        $<$<COMPILE_LANGUAGE:C>:-std=gnu99>
        $<$<COMPILE_LANGUAGE:CXX>:-std=c++17;-fno-rtti;-fno-exceptions;-fno-use-cxa-atexit;-Wno-register>
    )

    target_link_options(${_elf} PRIVATE
        -mcpu=cortex-m4
        -mthumb
        -mno-thumb-interwork
        -mfloat-abi=hard
        -mfpu=fpv4-sp-d16
        --specs=nano.specs
        -nostartfiles
        "-T${_sb_dir}/standalone_baseband.ld"
        "-Wl,--gc-sections"
        "-Wl,--defsym=STANDALONE_BB_FLASH_LEN=${SB_FLASH_SIZE}"
        "-Wl,--defsym=STANDALONE_BB_RAM_LEN=${SB_RAM_SIZE}"
        "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${target_name}.map"
    )

    find_program(_objcopy_bin NAMES "${CMAKE_OBJCOPY}" arm-none-eabi-objcopy REQUIRED)
    add_custom_command(
        OUTPUT "${SB_OUTPUT}"
        COMMAND "${_objcopy_bin}" -O binary "$<TARGET_FILE:${_elf}>" "${SB_OUTPUT}"
        DEPENDS ${_elf}
        VERBATIM
    )
    add_custom_target(${target_name} ALL DEPENDS "${SB_OUTPUT}")
endfunction()
