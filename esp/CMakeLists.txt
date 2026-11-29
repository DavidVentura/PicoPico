set(requires esp_timer esp_psram driver esp_driver_i2s esp_driver_spi esp_driver_gpio esp_wifi spi_flash log espressif__elf_loader)
if(CMAKE_BUILD_EARLY_EXPANSION)
    # IDF first evaluates this file in script mode only to collect requirements; custom commands aren't allowed there
    idf_component_register(REQUIRES ${requires})
    return()
endif()

include(${CMAKE_CURRENT_LIST_DIR}/../scripts/native_carts.cmake)
# carts that run cleanly in the host harness (tests/test_native_cart.c) and whose code fits in IRAM,
# where the ELF loader has to put it
set(ESP_CARTS carts/btnp.p8 carts/hello-world.p8 carts/map.p8 carts/rockets.p8 carts/shootingstar-2.p8
    carts/tennis.p8 carts/valdi.p8)
static_game_data(game_data "${ESP_CARTS}" "")
idf_component_register(SRCS "hello_world_main.c" "native_cart_loader.c" ${LBW_RUNTIME} ${game_data}
        INCLUDE_DIRS ".." ${LBW_INCLUDE_DIRS} "${GENERATED_DIR}"
        REQUIRES ${requires})
target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu11)

string(REPLACE "-elf-gcc" "-elf-strip" cart_strip ${CMAKE_C_COMPILER})
list(TRANSFORM LBW_INCLUDE_DIRS PREPEND -I OUTPUT_VARIABLE cart_includes)
file(GLOB cart_headers ${PICOPICO_DIR}/lua-but-worse/rt/*.h ${PICOPICO_DIR}/src/console_api.h)
foreach(cart ${ESP_CARTS})
    native_cart_sources(cart_source ${cart})
    get_filename_component(cart_name ${cart_source} NAME_WE)
    set(cart_elf ${CMAKE_CURRENT_BINARY_DIR}/${cart_name}.elf)
    # position-independent shared object whose entry point is cart_exports(); runtime, console API
    # and libc symbols stay undefined and are resolved by the ELF loader against the firmware
    add_custom_command(OUTPUT ${cart_elf}
        COMMAND ${CMAKE_C_COMPILER} -std=gnu11 -Os -mlongcalls
                -nostartfiles -nostdlib -fPIC -shared -e cart_exports
                -fdata-sections -ffunction-sections -Wl,--gc-sections -fvisibility=hidden
                ${cart_includes} ${cart_source} -o ${cart_elf}
        COMMAND ${cart_strip} --strip-unneeded --remove-section=.comment
                --remove-section=.xt.lit --remove-section=.xt.prop --remove-section=.xtensa.info ${cart_elf}
        DEPENDS ${cart_source} ${cart_headers}
        VERBATIM)
    # target_add_binary_data doesn't align its output, and the ELF loader only accepts 4-byte aligned images
    set(cart_embed ${CMAKE_CURRENT_BINARY_DIR}/${cart_name}_elf.S)
    file(WRITE ${cart_embed}
        ".section .rodata.embedded\n"
        ".balign 4\n"
        ".global _binary_${cart_name}_elf_start\n"
        "_binary_${cart_name}_elf_start:\n"
        ".incbin \"${cart_elf}\"\n"
        ".global _binary_${cart_name}_elf_end\n"
        "_binary_${cart_name}_elf_end:\n")
    set_source_files_properties(${cart_embed} PROPERTIES OBJECT_DEPENDS ${cart_elf})
    target_sources(${COMPONENT_LIB} PRIVATE ${cart_embed})
endforeach()
