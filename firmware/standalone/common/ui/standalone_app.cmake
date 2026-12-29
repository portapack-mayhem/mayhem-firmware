# Reusable CMake helper for building Cortex-M0 standalone applications (.ppmp)
# with Mayhem's standalone UI & portapack compatibility wrappers.
# Works both inside the Mayhem tree and out-of-tree with MAYHEM_ROOT set.
#
# Usage:
#   include("${MAYHEM_ROOT}/firmware/standalone/common/ui/standalone_app.cmake")
#   add_standalone_app(my_app
#       OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/my_app.ppmp"
#       SOURCES main.cpp my_view.cpp
#       [INCLUDES ...]
#       [LDSCRIPT ...]
#   )

get_filename_component(_STANDALONE_APP_UI_DIR "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)

function(add_standalone_app target_name)
    cmake_parse_arguments(SA "" "OUTPUT;LDSCRIPT" "SOURCES;INCLUDES;DEFINES" ${ARGN})

    if(NOT SA_OUTPUT)
        set(SA_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${target_name}.ppmp")
    endif()

    set(_ui_dir "${_STANDALONE_APP_UI_DIR}")
    get_filename_component(_fw_dir "${_ui_dir}/../../.." ABSOLUTE)
    if(NOT SA_LDSCRIPT)
        set(SA_LDSCRIPT "${_ui_dir}/standalone_app.ld")
    endif()

    set(_elf "${target_name}.elf")
    add_executable(${_elf}
        ${SA_SOURCES}
        "${_ui_dir}/ui.cpp"
        "${_ui_dir}/ui_widget.cpp"
        "${_ui_dir}/ui_painter.cpp"
        "${_ui_dir}/ui_focus.cpp"
        "${_ui_dir}/ui_text.cpp"
        "${_ui_dir}/ui_font_fixed_5x8.cpp"
        "${_ui_dir}/ui_font_fixed_8x16.cpp"
        "${_ui_dir}/theme.cpp"
        "${_ui_dir}/string_format.cpp"
        "${_ui_dir}/utility.cpp"
    )

    target_compile_features(${_elf} PRIVATE cxx_std_17)
    target_include_directories(${_elf} PRIVATE
        "${_ui_dir}"
        "${_fw_dir}/standalone/common"
        "${_fw_dir}/standalone/digitalrain"
        "${_fw_dir}/chibios-portapack/os/hal/platforms/LPC43xx_M0"
        "${_fw_dir}/chibios-portapack/os/hal/platforms/LPC43xx"
        "${_fw_dir}/chibios/os/ports/common/ARMCMx/CMSIS/include"
        "${_fw_dir}/common"
        ${SA_INCLUDES}
    )

    target_compile_definitions(${_elf} PRIVATE
        LPC43XX
        LPC43XX_M0
        __NEWLIB__
        TOOLCHAIN_GCC
        TOOLCHAIN_GCC_ARM
        ${SA_DEFINES}
    )

    target_compile_options(${_elf} PRIVATE
        -mcpu=cortex-m0
        -mthumb
        -Os
        --specs=nano.specs
        --specs=nosys.specs
        -ffunction-sections
        -fdata-sections
        -fno-common
        -fno-exceptions
        -fno-rtti
        -fno-unwind-tables
        -fno-asynchronous-unwind-tables
        -fno-use-cxa-atexit
        -Wall
        -Wextra
        -Wno-psabi
    )

    set_target_properties(${_elf} PROPERTIES
        SUFFIX ""
        LINK_DEPENDS "${SA_LDSCRIPT}"
    )

    target_link_options(${_elf} PRIVATE
        -mcpu=cortex-m0
        -mthumb
        --specs=nano.specs
        --specs=nosys.specs
        -nostartfiles
        "-T${SA_LDSCRIPT}"
        -Wl,--gc-sections
        -Wl,--build-id=none
        -Wl,-wrap,_malloc_r
        -Wl,-wrap,_free_r
    )

    find_program(_objcopy_bin NAMES "${CMAKE_OBJCOPY}" arm-none-eabi-objcopy REQUIRED)
    add_custom_command(
        OUTPUT "${SA_OUTPUT}"
        COMMAND "${_objcopy_bin}" -O binary "$<TARGET_FILE:${_elf}>" "${SA_OUTPUT}"
        DEPENDS ${_elf}
        VERBATIM
    )
    add_custom_target(${target_name} ALL DEPENDS "${SA_OUTPUT}")
endfunction()
