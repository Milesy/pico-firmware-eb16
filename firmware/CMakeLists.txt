cmake_minimum_required(VERSION 3.13)

# The Pico SDK is found through the PICO_SDK_PATH environment variable
# (or -DPICO_SDK_PATH=...).
set(PICO_BOARD pimoroni_pico_plus2_w_rp2350 CACHE STRING "Board")
include(pico_sdk_import.cmake)

project(eb16_recorder C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

add_executable(eb16_recorder src/main.c)
target_compile_options(eb16_recorder PRIVATE -Wall -Wextra -O2)
target_link_libraries(eb16_recorder pico_stdlib)

# No UART stdio: nothing may touch the recorder's input pins.
pico_enable_stdio_uart(eb16_recorder 0)
pico_enable_stdio_usb(eb16_recorder 1)

pico_add_extra_outputs(eb16_recorder)
