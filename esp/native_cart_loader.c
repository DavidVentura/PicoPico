#include <assert.h>
#include "esp_elf.h"
#include "esp_log.h"
#include "native_cart.h"
#include "rt.h"
#include "builtins.h"
#include "cart.h"
#include "console_api.h"

static const char* TAG = "native_cart";

// Everything a compiled cart may link against besides libc: the runtime, its builtins and the console API,
// each taken from the list that defines it, so nothing here can fall out of date.
#define EXPORT(sym) ESP_ELFSYM_EXPORT(sym),
#define EXPORT_BUILTIN(name) ESP_ELFSYM_EXPORT(rt_bi_##name),
#define EXPORT_CONSOLE(name) ESP_ELFSYM_EXPORT(p8_##name),
static const struct esp_elfsym cart_symbols[] = {
    RT_EXPORTS(EXPORT)
    RT_BUILTINS(EXPORT_BUILTIN)
    CONSOLE_API(EXPORT_CONSOLE)
    ESP_ELFSYM_END
};

static esp_elf_t elf;
static const rt_cart* cart;

bool native_cart_load(const uint8_t* image, size_t len) {
    assert(cart == NULL);
    int ret = esp_elf_register_symbol(cart_symbols);
    assert(ret == 0);

    ret = esp_elf_init(&elf);
    assert(ret == 0);
    ret = esp_elf_relocate(&elf, image, len);
    if (ret != 0) {
        ESP_LOGE(TAG, "failed to relocate cart image: %d", ret);
        esp_elf_deinit(&elf);
        return false;
    }

    // the cart's ELF entry point is cart_exports(), not a main(argc, argv)
    const rt_cart* (*entry)(void) = (const rt_cart* (*)(void))elf.entry;
    cart = entry();
    cart->run_main();
    return true;
}

bool native_cart_has(CartEntry entry) {
    return cart->has_entry(entry);
}

void native_cart_call(CartEntry entry) {
    cart->call_entry(entry);
}
