cmake_minimum_required(VERSION 3.16)

# Also supports an isolated build with the Mayhem source tree supplied as an SDK.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_SYSTEM_NAME Generic)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    project(cw_studio LANGUAGES CXX)
endif()
get_filename_component(overlay_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(MAYHEM_ROOT "${overlay_root}" CACHE PATH "Mayhem checkout providing the standalone ABI")
set(sdk "${MAYHEM_ROOT}/firmware")
if(NOT EXISTS "${sdk}/common/standalone_app.hpp")
    message(FATAL_ERROR "Set MAYHEM_ROOT to a Mayhem source checkout")
endif()

add_executable(cw_studio.elf main.cpp wave.cpp)
target_compile_features(cw_studio.elf PRIVATE cxx_std_17)
target_include_directories(cw_studio.elf PRIVATE
    "${sdk}/chibios-portapack/os/hal/platforms/LPC43xx_M0"
    "${sdk}/chibios-portapack/os/hal/platforms/LPC43xx"
    "${sdk}/chibios/os/ports/common/ARMCMx/CMSIS/include"
    "${overlay_root}/firmware/common" "${sdk}/standalone/digitalrain"
    "${sdk}/standalone/common/ui" "${sdk}/common")
target_compile_options(cw_studio.elf PRIVATE -mcpu=cortex-m0 -mthumb -Os
    -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti
    -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-use-cxa-atexit
    -Wall -Wextra -Wno-psabi)
set(script "${CMAKE_CURRENT_SOURCE_DIR}/standalone.ld")
set_target_properties(cw_studio.elf PROPERTIES LINK_DEPENDS "${script}" SUFFIX "")
target_link_options(cw_studio.elf PRIVATE -mcpu=cortex-m0 -mthumb -nostdlib
    "-T${script}" -Wl,--gc-sections -Wl,--build-id=none)
target_link_libraries(cw_studio.elf PRIVATE c gcc)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cw_studio.ppmp"
    COMMAND "${CMAKE_OBJCOPY}" -O binary $<TARGET_FILE:cw_studio.elf> "${CMAKE_CURRENT_BINARY_DIR}/cw_studio.ppmp"
    DEPENDS cw_studio.elf VERBATIM)
add_custom_target(cw_studio_app ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/cw_studio.ppmp")
