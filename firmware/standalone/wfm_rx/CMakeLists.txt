cmake_minimum_required(VERSION 3.16)

# Standalone project that builds BOTH:
#   - wfm_rx.ppmp (Cortex-M0 standalone WFM receiver UI)
#   - wfm_rx.ppbb (Cortex-M4 standalone WFM baseband + I2S audio DMA)
#
# Can be built in-tree (as part of standalone_apps) OR completely out-of-tree:
#   cmake -S firmware/standalone/wfm_rx -B build-wfm-rx -G Ninja \
#         -DCMAKE_C_COMPILER=arm-none-eabi-gcc \
#         -DCMAKE_CXX_COMPILER=arm-none-eabi-g++ \
#         -DCMAKE_OBJCOPY=arm-none-eabi-objcopy
#   cmake --build build-wfm-rx

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_SYSTEM_NAME Generic)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    project(wfm_rx LANGUAGES C CXX)
endif()

get_filename_component(overlay_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(MAYHEM_ROOT "${overlay_root}" CACHE PATH "Mayhem checkout providing standalone ABI and baseband SDK")
set(sdk "${MAYHEM_ROOT}/firmware")
if(NOT EXISTS "${sdk}/common/standalone_app.hpp")
    message(FATAL_ERROR "Set MAYHEM_ROOT to a Mayhem source checkout")
endif()

# --- 1. Cortex-M0 Standalone WFM Receiver UI (.ppmp) ---
set(ui_dir "${sdk}/standalone/common/ui")
add_executable(wfm_rx.elf
    main.cpp
    wfm_rx_view.cpp
    "${ui_dir}/ui.cpp"
    "${ui_dir}/ui_widget.cpp"
    "${ui_dir}/ui_painter.cpp"
    "${ui_dir}/ui_focus.cpp"
    "${ui_dir}/ui_text.cpp"
    "${ui_dir}/ui_font_fixed_5x8.cpp"
    "${ui_dir}/ui_font_fixed_8x16.cpp"
    "${ui_dir}/theme.cpp"
    "${ui_dir}/string_format.cpp"
    "${ui_dir}/utility.cpp"
)
target_compile_features(wfm_rx.elf PRIVATE cxx_std_17)
target_include_directories(wfm_rx.elf PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${sdk}/standalone/common"
    "${ui_dir}"
    "${sdk}/standalone/digitalrain"
    "${sdk}/chibios-portapack/os/hal/platforms/LPC43xx_M0"
    "${sdk}/chibios-portapack/os/hal/platforms/LPC43xx"
    "${sdk}/chibios/os/ports/common/ARMCMx/CMSIS/include"
    "${sdk}/common"
)
target_compile_definitions(wfm_rx.elf PRIVATE
    LPC43XX
    LPC43XX_M0
    __NEWLIB__
    TOOLCHAIN_GCC
    TOOLCHAIN_GCC_ARM
)
target_compile_options(wfm_rx.elf PRIVATE
    -mcpu=cortex-m0 -mthumb -Os
    --specs=nano.specs --specs=nosys.specs
    -ffunction-sections -fdata-sections -fno-common
    -fno-exceptions -fno-rtti
    -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-use-cxa-atexit
    -Wall -Wextra -Wno-psabi
)
set(m0_script "${CMAKE_CURRENT_SOURCE_DIR}/standalone.ld")
set_target_properties(wfm_rx.elf PROPERTIES LINK_DEPENDS "${m0_script}" SUFFIX "")
target_link_options(wfm_rx.elf PRIVATE
    -mcpu=cortex-m0 -mthumb
    --specs=nano.specs --specs=nosys.specs
    -nostartfiles
    "-T${m0_script}"
    -Wl,--gc-sections
    -Wl,--build-id=none
    -Wl,-wrap,_malloc_r
    -Wl,-wrap,_free_r
)

find_program(OBJCOPY_BIN NAMES "${CMAKE_OBJCOPY}" arm-none-eabi-objcopy REQUIRED)
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/wfm_rx.ppmp"
    COMMAND "${OBJCOPY_BIN}" -O binary $<TARGET_FILE:wfm_rx.elf> "${CMAKE_CURRENT_BINARY_DIR}/wfm_rx.ppmp"
    DEPENDS wfm_rx.elf
    VERBATIM
)
add_custom_target(wfm_rx_app ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/wfm_rx.ppmp")

# --- 2. Cortex-M4 Standalone WFM Baseband (.ppbb) ---
include("${sdk}/standalone/common/baseband/standalone_baseband.cmake")
add_standalone_baseband(wfm_rx_bb
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/wfm_rx.ppbb"
    SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/wfm_rx_bb.cpp"
        "${sdk}/baseband/audio_dma.cpp"
        "${sdk}/baseband/tone_gen.cpp"
        "${sdk}/baseband/dsp_decimate.cpp"
        "${sdk}/baseband/dsp_demodulate.cpp"
        "${sdk}/baseband/fxpt_atan2.cpp"
        "${sdk}/common/buffer.cpp"
        "${sdk}/common/dsp_fir_taps.cpp"
        "${sdk}/common/dsp_iir.cpp"
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}"
    FLASH_SIZE 40k
    RAM_SIZE 56k
)
