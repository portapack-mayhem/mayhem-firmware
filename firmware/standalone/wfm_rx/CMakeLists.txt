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

# --- 1. Cortex-M0 Standalone WFM Receiver UI (raw M0 binary) ---
include("${sdk}/standalone/common/ui/standalone_app.cmake")
add_standalone_app(wfm_rx_m0
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/wfm_rx.m0.bin"
    SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/main.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/wfm_rx_view.cpp"
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}"
)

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
    RAM_SIZE 36k
)

# --- 3. Single-file self-contained bundle (wfm_rx.ppmp = M0 + M4 + PPBB trailer) ---
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/wfm_rx.ppmp"
    COMMAND python3 "${sdk}/standalone/common/baseband/bundle_ppmp.py"
        "${CMAKE_CURRENT_BINARY_DIR}/wfm_rx.m0.bin"
        "${CMAKE_CURRENT_BINARY_DIR}/wfm_rx.ppbb"
        "${CMAKE_CURRENT_BINARY_DIR}/wfm_rx.ppmp"
    DEPENDS wfm_rx_m0 wfm_rx_bb "${CMAKE_CURRENT_BINARY_DIR}/wfm_rx.m0.bin" "${CMAKE_CURRENT_BINARY_DIR}/wfm_rx.ppbb"
    VERBATIM
)
add_custom_target(wfm_rx_app ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/wfm_rx.ppmp")
