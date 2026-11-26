# Flash stress test for the PIN counter design. Not part of the firmware.
# Build: cmake -S tools/flash-stress -B build-flash-stress -G Ninja
#        -DPICO_SDK_PATH=<pico-sdk> -DPICO_BOARD=pico2
cmake_minimum_required(VERSION 3.13)
include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)
project(flash_stress C CXX ASM)
pico_sdk_init()

add_executable(flash_stress main.c)
target_link_libraries(flash_stress pico_stdlib pico_flash hardware_flash pico_bootrom)
pico_enable_stdio_usb(flash_stress 1)
pico_enable_stdio_uart(flash_stress 0)
# Pico HSM's partition table lives inside its firmware image. Flashing an
# image without one leaves the chip with no partition table, so this one
# carries the same table and sees the data partition where the firmware does.
pico_embed_pt_in_binary(flash_stress ${CMAKE_CURRENT_LIST_DIR}/../../pico-keys-sdk/config/rp2350/pt.json)
pico_add_extra_outputs(flash_stress)
