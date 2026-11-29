set(requires esp_timer esp_psram driver esp_driver_i2s esp_driver_spi esp_driver_gpio esp_driver_uart esp_driver_ledc esp_wifi spi_flash log esp_mm esp_partition hal heap nvs_flash)
if(CMAKE_BUILD_EARLY_EXPANSION)
    # IDF first evaluates this file in script mode only to collect requirements; custom commands aren't allowed there
    idf_component_register(REQUIRES ${requires})
    return()
endif()

include(${CMAKE_CURRENT_LIST_DIR}/../scripts/native_carts.cmake)
# carts that run cleanly in the host harness (tests/test_native_cart.c)
set(ESP_CARTS carts/aalpaca.p8 carts/awake.p8 carts/btnp.p8 carts/cartdata.p8 carts/celeste.p8 carts/hello-world.p8 carts/map.p8
    carts/nano_villager.p8 carts/pigments.p8 carts/pumpkin.p8 carts/rockets.p8 carts/shootingstar-2.p8
    carts/square_jump.p8 carts/tennis.p8 carts/terranova.p8 carts/valdi.p8)
static_game_data(game_data "${ESP_CARTS}")

file(GLOB cart_headers ${PICOPICO_DIR}/lua-but-worse/rt/*.h ${PICOPICO_DIR}/src/console_api.h)
set(cart_vector_asm ${CMAKE_CURRENT_BINARY_DIR}/cart_vector.S)
set(cart_vector_ld ${CMAKE_CURRENT_BINARY_DIR}/cart_vector.ld)
add_custom_command(OUTPUT ${cart_vector_asm} ${cart_vector_ld}
    COMMAND ${PYTHON3} ${PICOPICO_DIR}/scripts/cart_vector.py --asm ${cart_vector_asm} --ld ${cart_vector_ld}
    DEPENDS ${PICOPICO_DIR}/scripts/cart_vector.py ${cart_headers}
    VERBATIM)

idf_component_register(SRCS "hello_world_main.c" "native_cart_loader.c" ${LBW_RUNTIME} ${game_data} ${cart_vector_asm}
        INCLUDE_DIRS ".." ${LBW_INCLUDE_DIRS} "${GENERATED_DIR}"
        LDFRAGMENTS "linker.lf"
        REQUIRES ${requires})
target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu11)
# nothing in the firmware calls the vector; the loader only reads its ABI word
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u cart_vector")

set(cart_ld ${CMAKE_CURRENT_BINARY_DIR}/cart.ld)
add_custom_command(OUTPUT ${cart_ld}
    COMMAND ${CMAKE_C_COMPILER} -E -P -x c -undef -I${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/cart.ld.in -o ${cart_ld}
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/cart.ld.in ${CMAKE_CURRENT_LIST_DIR}/cart_layout.h
    VERBATIM)

string(REPLACE "-elf-gcc" "-elf-objcopy" cart_objcopy ${CMAKE_C_COMPILER})
list(TRANSFORM LBW_INCLUDE_DIRS PREPEND -I OUTPUT_VARIABLE cart_includes)
# An image is linked twice: at offset 0, which tells its size, then for where pack_carts.py places it in its
# first flash page (cart_offset.ld, which cart.ld includes from the first directory it's found in).
set(cart_probe_dir ${CMAKE_CURRENT_BINARY_DIR}/carts/probe)
set(cart_offsets_dir ${CMAKE_CURRENT_BINARY_DIR}/carts/offsets)
file(WRITE ${cart_probe_dir}/cart_offset.ld "cart_offset = 0;\n")
set(cart_link_flags -nostdlib -nostartfiles -Wl,--gc-sections -Wl,--orphan-handling=error)
set(cart_probes)
set(cart_offset_scripts)
set(cart_images)
foreach(cart ${ESP_CARTS})
    native_cart_sources(cart_source ${cart})
    get_filename_component(cart_name ${cart_source} NAME_WE)
    set(cart_obj ${CMAKE_CURRENT_BINARY_DIR}/carts/${cart_name}.o)
    set(cart_probe ${cart_probe_dir}/${cart_name}.bin)
    set(cart_offset_ld ${cart_offsets_dir}/${cart_name}/cart_offset.ld)
    set(cart_elf ${CMAKE_CURRENT_BINARY_DIR}/${cart_name}.elf)
    set(cart_image ${CMAKE_CURRENT_BINARY_DIR}/carts/${cart_name}.bin)
    # linked for the fixed windows in cart_layout.h, so the image needs no relocation; calls to the firmware are
    # call8s to the vector, which is why -mlongcalls stays off
    add_custom_command(OUTPUT ${cart_obj}
        COMMAND ${CMAKE_C_COMPILER} -std=gnu11 -Os -ffunction-sections -fdata-sections ${cart_includes}
                -c ${cart_source} -o ${cart_obj}
        DEPENDS ${cart_source} ${cart_headers}
        VERBATIM)
    add_custom_command(OUTPUT ${cart_probe}
        COMMAND ${CMAKE_C_COMPILER} ${cart_link_flags} -Wl,-L,${cart_probe_dir} -Wl,-L,${CMAKE_CURRENT_BINARY_DIR}
                -Wl,-T,${cart_ld} ${cart_obj} -o ${cart_probe_dir}/${cart_name}.elf
        COMMAND ${cart_objcopy} -O binary ${cart_probe_dir}/${cart_name}.elf ${cart_probe}
        DEPENDS ${cart_obj} ${cart_ld} ${cart_vector_ld}
        VERBATIM)
    add_custom_command(OUTPUT ${cart_image}
        COMMAND ${CMAKE_C_COMPILER} ${cart_link_flags} -Wl,-L,${cart_offsets_dir}/${cart_name} -Wl,-L,${CMAKE_CURRENT_BINARY_DIR}
                -Wl,-T,${cart_ld} ${cart_obj} -o ${cart_elf}
        COMMAND ${cart_objcopy} -O binary ${cart_elf} ${cart_image}
        DEPENDS ${cart_obj} ${cart_ld} ${cart_vector_ld} ${cart_offset_ld}
        VERBATIM)
    list(APPEND cart_probes ${cart_probe})
    list(APPEND cart_offset_scripts ${cart_offset_ld})
    list(APPEND cart_images ${cart_image})
endforeach()

add_custom_command(OUTPUT ${cart_offset_scripts}
    COMMAND ${PYTHON3} ${PICOPICO_DIR}/scripts/pack_carts.py --offsets ${cart_offsets_dir} ${cart_probes}
    DEPENDS ${PICOPICO_DIR}/scripts/pack_carts.py ${CMAKE_CURRENT_LIST_DIR}/cart_layout.h ${cart_probes}
    VERBATIM)

set(carts_bin ${CMAKE_BINARY_DIR}/carts.bin)
add_custom_command(OUTPUT ${carts_bin}
    COMMAND ${PYTHON3} ${PICOPICO_DIR}/scripts/pack_carts.py --out ${carts_bin} ${cart_images}
    DEPENDS ${PICOPICO_DIR}/scripts/pack_carts.py ${CMAKE_CURRENT_LIST_DIR}/cart_layout.h ${cart_images}
    VERBATIM)
add_custom_target(carts_image ALL DEPENDS ${carts_bin})
esptool_py_flash_to_partition(flash carts ${carts_bin})
