# esp_driver_usb_serial_jtag for the debug console when the chip's own USB port is ESP-IDF's console
# (esp/debug_console.c); on a chip without one it builds nothing
set(requires esp_timer esp_psram driver esp_driver_i2s esp_driver_spi esp_driver_gpio esp_driver_uart esp_driver_ledc esp_driver_usb_serial_jtag esp_wifi esp_netif esp_event lwip esp_http_server spi_flash log esp_mm esp_partition hal heap nvs_flash esp_app_format perfmon)
if(CMAKE_BUILD_EARLY_EXPANSION)
    # IDF first evaluates this file in script mode only to collect requirements; custom commands aren't allowed there
    idf_component_register(REQUIRES ${requires})
    return()
endif()

include(${CMAKE_CURRENT_LIST_DIR}/../scripts/native_carts.cmake)
# Games to install from this build's catalogue (scripts/serve_carts.py) or with scripts/install_game.py: carts that
# run cleanly in the host harness (tests/test_native_cart.c), and the EXTRA_CARTS. None come with the firmware, so
# flashing it leaves the games installed as they were.
set(ESP_CARTS carts/aalpaca/aalpaca.p8 carts/awake/awake.p8 carts/btnp/btnp.p8 carts/cartdata/cartdata.p8
    carts/celeste/celeste.p8 carts/hello-world/hello-world.p8 carts/map/map.p8 carts/nano_villager/nano_villager.p8
    carts/pigments/pigments.p8 carts/pumpkin/pumpkin.p8 carts/rockets/rockets.p8
    carts/shootingstar-2/shootingstar-2.p8 carts/square_jump/square_jump.p8 carts/tennis/tennis.p8
    carts/terranova/terranova.p8 carts/valdi/valdi.p8)
static_game_data(game_data)
set(games_plan ${CMAKE_CURRENT_BINARY_DIR}/games.json)
# Required, as leaving it out would build every game, which is slow when only a few are wanted: all says so.
set(ESP_GAMES "" CACHE STRING "the games to build carts for: all, or their ids separated by commas")
if(NOT ESP_GAMES)
    message(FATAL_ERROR "set ESP_GAMES to all, or to the ids of the games to build separated by commas")
endif()
cart_games(esp_carts ${games_plan} ${ESP_GAMES} ${ESP_CARTS} ${EXTRA_CARTS})

file(GLOB cart_headers ${PICOPICO_DIR}/lua-but-worse/rt/*.h ${PICOPICO_DIR}/src/console_api.h)
# carts are linked for the chip's own windows and carry its ABI
idf_build_get_property(target IDF_TARGET)
set(cart_vector_asm ${CMAKE_CURRENT_BINARY_DIR}/cart_vector.S)
set(cart_vector_ld ${CMAKE_CURRENT_BINARY_DIR}/cart_vector.ld)
add_custom_command(OUTPUT ${cart_vector_asm} ${cart_vector_ld}
    COMMAND ${PYTHON3} ${PICOPICO_DIR}/scripts/cart_vector.py --asm ${cart_vector_asm} --ld ${cart_vector_ld} --target ${target}
    DEPENDS ${PICOPICO_DIR}/scripts/cart_vector.py ${cart_headers}
    VERBATIM)

idf_component_register(SRCS "hello_world_main.c" "native_cart_loader.c" "cart_store.c" ${LBW_RUNTIME} ${game_data} ${cart_vector_asm}
        INCLUDE_DIRS ".." ${LBW_INCLUDE_DIRS} "${GENERATED_DIR}"
        LDFRAGMENTS "linker.lf"
        REQUIRES ${requires})
target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu11)
# nothing in the firmware calls the vector; the loader only reads its ABI word
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u cart_vector")
# esp/crash_record.c keeps what the panic handler reports, for after the reboot
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")

set(cart_ld ${CMAKE_CURRENT_BINARY_DIR}/cart.ld)
# sdkconfig.h names the chip, whose windows cart_windows.h picks
idf_build_get_property(config_dir CONFIG_DIR)
file(GLOB cart_windows_headers ${CMAKE_CURRENT_LIST_DIR}/cart_windows*.h)
add_custom_command(OUTPUT ${cart_ld}
    COMMAND ${CMAKE_C_COMPILER} -E -P -x c -undef -I${CMAKE_CURRENT_LIST_DIR} -I${config_dir} ${CMAKE_CURRENT_LIST_DIR}/cart.ld.in -o ${cart_ld}
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/cart.ld.in ${CMAKE_CURRENT_LIST_DIR}/cart_layout.h ${cart_windows_headers}
        ${config_dir}/sdkconfig.h
    VERBATIM)

string(REPLACE "-elf-gcc" "-elf-objcopy" cart_objcopy ${CMAKE_C_COMPILER})
list(TRANSFORM LBW_INCLUDE_DIRS PREPEND -I OUTPUT_VARIABLE cart_includes)
set(cart_files)
foreach(cart ${esp_carts})
    native_cart_sources(cart_source ${cart})
    get_filename_component(cart_name ${cart_source} NAME_WE)
    set(cart_obj ${CMAKE_CURRENT_BINARY_DIR}/carts/${cart_name}.o)
    set(cart_elf ${CMAKE_CURRENT_BINARY_DIR}/${cart_name}.elf)
    set(cart_image ${CMAKE_CURRENT_BINARY_DIR}/carts/${cart_name}.bin)
    set(cart_file ${CMAKE_CURRENT_BINARY_DIR}/carts/${cart_name}.cart)
    # calls to the firmware are call8s to the vector, which is why -mlongcalls stays off
    add_custom_command(OUTPUT ${cart_obj}
        COMMAND ${CMAKE_C_COMPILER} -std=gnu11 -Os -ffunction-sections -fdata-sections ${cart_includes}
                -c ${cart_source} -o ${cart_obj}
        DEPENDS ${cart_source} ${cart_headers}
        VERBATIM)
    # linked for the start of the windows in cart_layout.h; --emit-relocs keeps what cart_file.py needs to let
    # the image run from anywhere in its page
    add_custom_command(OUTPUT ${cart_file}
        COMMAND ${CMAKE_C_COMPILER} -nostdlib -nostartfiles -Wl,--gc-sections -Wl,--orphan-handling=error
                -Wl,--emit-relocs -Wl,-L,${CMAKE_CURRENT_BINARY_DIR} -Wl,-T,${cart_ld} ${cart_obj} -o ${cart_elf}
        COMMAND ${cart_objcopy} -O binary ${cart_elf} ${cart_image}
        COMMAND ${PYTHON3} ${PICOPICO_DIR}/scripts/cart_file.py --target ${target} --elf ${cart_elf} --image ${cart_image}
                --out ${cart_file}
        DEPENDS ${cart_obj} ${cart_ld} ${cart_vector_ld} ${PICOPICO_DIR}/scripts/cart_file.py
                ${PICOPICO_DIR}/scripts/cart_windows.py ${cart_windows_headers}
        VERBATIM)
    list(APPEND cart_files ${cart_file})
endforeach()

games_manifest(games_txt ${CMAKE_CURRENT_BINARY_DIR}/carts ${games_plan} ${esp_carts})
add_custom_target(cart_files ALL DEPENDS ${cart_files} ${games_txt})
