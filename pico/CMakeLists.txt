cmake_minimum_required(VERSION 3.13)

# The Neo-Pool link adapter for the Raspberry Pi Pico 2 W (RP2350) or the original Pico W (RP2040), both with
# the CYW43439 Wi-Fi chip. One build per board; the settings live in the last 4 KB of the board's flash (4 MB on
# a Pico 2 W, 2 MB on a Pico W: config.h takes it from the board header) and the page builds a UF2 for either.
#   cmake -B build       -DPICO_BOARD=pico2_w -DPICO_SDK_PATH=/path/to/pico-sdk adapter/pico   -> npl_adapter.uf2
#   cmake -B build-picow -DPICO_BOARD=pico_w  -DPICO_SDK_PATH=/path/to/pico-sdk adapter/pico   -> (rename to npl_adapter_picow.uf2)
set(PICO_BOARD pico2_w CACHE STRING "Board")
if (NOT PICO_BOARD STREQUAL "pico2_w" AND NOT PICO_BOARD STREQUAL "pico_w")
    message(FATAL_ERROR "PICO_BOARD is '${PICO_BOARD}' (from an old build folder's cache?): this firmware needs pico2_w or pico_w. Delete the build folder or pass -DPICO_BOARD=pico2_w")
endif()
if (DEFINED ENV{PICO_SDK_PATH} AND NOT PICO_SDK_PATH)
    set(PICO_SDK_PATH $ENV{PICO_SDK_PATH})
endif()
include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(npl_adapter C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

add_executable(npl_adapter
    main.c
    ../bridge.c
    ../linetest.c
    ../npsm.c
    ../lsn.c
    ../p2p.c
    ../chan.c
    ../npl_sec.c
    ../npl_ota.c
    ../link/link.c
    ../radio/radio_pico.c
    ../radio/radio_net.c
    ../radio/radio_link.c
    ../radio/http_parse.c
    ../radio/rb_json.c
    ../radio/rss_net.c
)
# the Mega Drive Media Centre's radio (../radio): MP3 decoding only on the Pico 2 W; the Pico W answers MDMC
# with "no radio on this Pico"
if (PICO_BOARD STREQUAL "pico2_w")
    target_sources(npl_adapter PRIVATE ../radio/radio_dsp.c)
endif()
pico_generate_pio_header(npl_adapter ${CMAKE_CURRENT_LIST_DIR}/../radio/mdmc_link.pio)
pico_generate_pio_header(npl_adapter ${CMAKE_CURRENT_LIST_DIR}/../radio/msmc_link.pio)
pico_generate_pio_header(npl_adapter ${CMAKE_CURRENT_LIST_DIR}/../radio/mdls_link.pio)
target_include_directories(npl_adapter PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/.. ${CMAKE_CURRENT_LIST_DIR}/../radio)
target_link_libraries(npl_adapter
    pico_stdlib
    hardware_pio
    hardware_dma
    pico_bootrom
    pico_flash
    pico_rand
    pico_unique_id
    hardware_flash
    pico_multicore
    hardware_pwm
    pico_cyw43_arch_lwip_poll
    pico_lwip_mqtt
    pico_lwip_mbedtls
    pico_mbedtls
)
target_include_directories(npl_adapter PRIVATE ${CMAKE_CURRENT_LIST_DIR}/lwip)
target_compile_definitions(npl_adapter PRIVATE MBEDTLS_CONFIG_FILE=\"mbedtls_config.h\")

pico_enable_stdio_usb(npl_adapter 1)
pico_enable_stdio_uart(npl_adapter 0)

pico_add_extra_outputs(npl_adapter)

# Pico 2 W: firmware updates over Wi-Fi need two slots in the flash (ab_layout.json, ../npl_ota.h). The file for
# USB / the page, npl_adapter_ab.uf2, carries the partition table and puts the firmware in slot A; the page sends
# the same image over Wi-Fi into the other slot. (npl_adapter.uf2, the build as it is, stays for picotool and
# tests; the workflow publishes npl_adapter_ab.uf2 under the name npl_adapter.uf2.)
if (PICO_BOARD STREQUAL "pico2_w")
    find_package(Python3 COMPONENTS Interpreter)
    if (Python3_FOUND)
        add_custom_command(TARGET npl_adapter POST_BUILD
            COMMAND picotool partition create ${CMAKE_CURRENT_LIST_DIR}/ab_layout.json ${CMAKE_CURRENT_BINARY_DIR}/ab_layout.uf2
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/make_ab_uf2.py ${CMAKE_CURRENT_BINARY_DIR}/npl_adapter.uf2
                    ${CMAKE_CURRENT_BINARY_DIR}/ab_layout.uf2 ${CMAKE_CURRENT_LIST_DIR}/../npl_ota.h ${CMAKE_CURRENT_LIST_DIR}/ab_layout.json
                    ${CMAKE_CURRENT_BINARY_DIR}/npl_adapter_ab.uf2
            VERBATIM)
    else()
        message(WARNING "No Python: npl_adapter_ab.uf2 (the file with the two-slot layout) won't be made")
    endif()
endif()

set(NPL_FW_BUILD "local" CACHE STRING "Build name printed at power-on (the workflow passes the commit)")
target_compile_definitions(npl_adapter PRIVATE NPL_FW_BUILD="${NPL_FW_BUILD}")
# Force the build tag to stay in the image even with --gc-sections
target_link_options(npl_adapter PRIVATE -Wl,-u,build_tag)
