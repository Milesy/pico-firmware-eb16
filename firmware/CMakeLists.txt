cmake_minimum_required(VERSION 3.13)

# The Pico SDK is found through the PICO_SDK_PATH environment variable
# (or -DPICO_SDK_PATH=...).
set(PICO_BOARD pimoroni_pico_plus2_w_rp2350 CACHE STRING "Board")
include(pico_sdk_import.cmake)

project(eb16_recorder C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

# What both builds are made of.
set(RECORDER_SOURCES src/pins.c src/sysclock.c src/capture.c src/counters.c
    src/recorder.c src/session.c)
# The decoding loop has to keep up with bursts.
set_source_files_properties(src/recorder.c PROPERTIES COMPILE_OPTIONS -O3)

function(eb16_firmware name)
    pico_generate_pio_header(${name} ${CMAKE_CURRENT_LIST_DIR}/src/capture.pio)
    pico_generate_pio_header(${name} ${CMAKE_CURRENT_LIST_DIR}/src/counters.pio)
    # Output waits for the laptop to take it rather than being dropped after
    # half a second. Meanwhile entries queue up, and any that no longer fit are
    # counted. (After a minute output is dropped; entry numbers show the gap.)
    target_compile_definitions(${name} PRIVATE
        PICO_STDIO_USB_STDOUT_TIMEOUT_US=60000000)
    target_compile_options(${name} PRIVATE -Wall -Wextra -O2)
    target_link_libraries(${name} pico_stdlib pico_multicore hardware_pio
        hardware_dma hardware_clocks)
    # No UART stdio: nothing may touch the recorder's input pins.
    pico_enable_stdio_uart(${name} 0)
    pico_enable_stdio_usb(${name} 1)
    pico_add_extra_outputs(${name})
endfunction()

add_executable(eb16_recorder src/main.c ${RECORDER_SOURCES})
eb16_firmware(eb16_recorder)

# Test builds, never part of a normal build: -DEB16_BENCH=ON adds eb16_bench,
# which generates signals on GPIO 0, 1, 26, 27 and 28 (leave them unconnected).
option(EB16_BENCH "Also build the bench test firmware" OFF)
if(EB16_BENCH)
    add_executable(eb16_bench src/bench_main.c ${RECORDER_SOURCES})
    pico_generate_pio_header(eb16_bench ${CMAKE_CURRENT_LIST_DIR}/src/bench_gen.pio)
    eb16_firmware(eb16_bench)
    target_compile_definitions(eb16_bench PRIVATE DIAG_RECORDS=16)
endif()
