cmake_minimum_required(VERSION 3.13)

# The Pico SDK is found through the PICO_SDK_PATH environment variable
# (or -DPICO_SDK_PATH=...).
set(PICO_BOARD pimoroni_pico_plus2_w_rp2350 CACHE STRING "Board")
include(pico_sdk_import.cmake)

project(eb16_recorder C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

add_executable(eb16_recorder src/main.c src/pins.c)
target_compile_options(eb16_recorder PRIVATE -Wall -Wextra -O2)
target_link_libraries(eb16_recorder pico_stdlib)

# No UART stdio: nothing may touch the recorder's input pins.
pico_enable_stdio_uart(eb16_recorder 0)
pico_enable_stdio_usb(eb16_recorder 1)

pico_add_extra_outputs(eb16_recorder)

# Test builds, never part of a normal build: -DEB16_BENCH=ON adds eb16_bench,
# which generates signals on GPIO 0, 1, 26, 27 and 28 (leave them unconnected).
option(EB16_BENCH "Also build the bench test firmware" OFF)
if(EB16_BENCH)
    add_executable(eb16_bench src/bench_main.c src/pins.c src/capture.c
        src/recorder.c src/counters.c src/sysclock.c)
    pico_generate_pio_header(eb16_bench ${CMAKE_CURRENT_LIST_DIR}/src/counters.pio)
    pico_generate_pio_header(eb16_bench ${CMAKE_CURRENT_LIST_DIR}/src/bench_gen.pio)
    pico_generate_pio_header(eb16_bench ${CMAKE_CURRENT_LIST_DIR}/src/capture.pio)
    target_compile_options(eb16_bench PRIVATE -Wall -Wextra -O2)
    target_link_libraries(eb16_bench pico_stdlib pico_multicore hardware_pio
        hardware_dma hardware_clocks)
    pico_enable_stdio_uart(eb16_bench 0)
    pico_enable_stdio_usb(eb16_bench 1)
    pico_add_extra_outputs(eb16_bench)
endif()
