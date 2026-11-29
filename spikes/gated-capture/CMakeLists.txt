cmake_minimum_required(VERSION 3.13)

# SPIKE TEST BUILD. It drives GPIO 0, 1, 26, 27 and 28: leave them
# unconnected. The Pico SDK is found through PICO_SDK_PATH.
set(PICO_BOARD pimoroni_pico_plus2_w_rp2350 CACHE STRING "Board")
set(FIRMWARE ${CMAKE_CURRENT_LIST_DIR}/../../firmware)
include(${FIRMWARE}/pico_sdk_import.cmake)

project(gated_spike C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

# The recorder's own pin code, unchanged, and its signal generator. The clock
# is left at the SDK's default, the rated 150 MHz.
add_executable(gated_spike main.c ${FIRMWARE}/src/pins.c)
pico_generate_pio_header(gated_spike ${CMAKE_CURRENT_LIST_DIR}/gated.pio)
pico_generate_pio_header(gated_spike ${FIRMWARE}/src/bench_gen.pio)
target_include_directories(gated_spike PRIVATE ${FIRMWARE}/src ${CMAKE_CURRENT_LIST_DIR})
target_compile_options(gated_spike PRIVATE -Wall -Wextra -O3)
target_link_libraries(gated_spike pico_stdlib hardware_pio hardware_dma hardware_clocks)
pico_enable_stdio_uart(gated_spike 0)
pico_enable_stdio_usb(gated_spike 1)
pico_add_extra_outputs(gated_spike)
