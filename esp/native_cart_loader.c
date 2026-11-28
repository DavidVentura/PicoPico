#include <assert.h>
#include "esp_elf.h"
#include "esp_log.h"
#include "native_cart.h"
#include "native_cart_api.h"

static const char* TAG = "native_cart";

#define EXPORT_CART_API(name) ESP_ELFSYM_EXPORT(cart_api_##name),

// Everything a natively compiled cart may link against besides libc: the console API and the
// public lua-but-worse runtime, which lives once in the firmware.
static const struct esp_elfsym cart_symbols[] = {
    NATIVE_CART_API(EXPORT_CART_API)
    ESP_ELFSYM_EXPORT(cart_api_time),
    ESP_ELFSYM_EXPORT(GETMETATAB),
    ESP_ELFSYM_EXPORT(GETSTR),
    ESP_ELFSYM_EXPORT(GETSTRP),
    ESP_ELFSYM_EXPORT(GETTAB),
    ESP_ELFSYM_EXPORT(GETTFUN),
    ESP_ELFSYM_EXPORT(__bool),
    ESP_ELFSYM_EXPORT(__call),
    ESP_ELFSYM_EXPORT(__decref),
    ESP_ELFSYM_EXPORT(__direct_call),
    ESP_ELFSYM_EXPORT(__get_bool),
    ESP_ELFSYM_EXPORT(__get_int),
    ESP_ELFSYM_EXPORT(__get_num),
    ESP_ELFSYM_EXPORT(__get_str),
    ESP_ELFSYM_EXPORT(__get_tab),
    ESP_ELFSYM_EXPORT(__internal_debug_assert_eq),
    ESP_ELFSYM_EXPORT(__internal_debug_str_len),
    ESP_ELFSYM_EXPORT(__internal_debug_str_used),
    ESP_ELFSYM_EXPORT(__internal_debug_tables_used),
    ESP_ELFSYM_EXPORT(__mbool),
    ESP_ELFSYM_EXPORT(__opt_bool),
    ESP_ELFSYM_EXPORT(__opt_int),
    ESP_ELFSYM_EXPORT(__opt_num),
    ESP_ELFSYM_EXPORT(__opt_value),
    ESP_ELFSYM_EXPORT(_abs),
    ESP_ELFSYM_EXPORT(_add),
    ESP_ELFSYM_EXPORT(_alloc_captured),
    ESP_ELFSYM_EXPORT(_atan2),
    ESP_ELFSYM_EXPORT(_captured),
    ESP_ELFSYM_EXPORT(_ceil),
    ESP_ELFSYM_EXPORT(_concat),
    ESP_ELFSYM_EXPORT(_cos),
    ESP_ELFSYM_EXPORT(_decref),
    ESP_ELFSYM_EXPORT(_decref_captured),
    ESP_ELFSYM_EXPORT(_div),
    ESP_ELFSYM_EXPORT(_diveq),
    ESP_ELFSYM_EXPORT(_equal),
    ESP_ELFSYM_EXPORT(_find_str_index),
    ESP_ELFSYM_EXPORT(_floor_div),
    ESP_ELFSYM_EXPORT(_foreach),
    ESP_ELFSYM_EXPORT(_foreach_tvalue),
    ESP_ELFSYM_EXPORT(_geq),
    ESP_ELFSYM_EXPORT(_grow_strings_to),
    ESP_ELFSYM_EXPORT(_gt),
    ESP_ELFSYM_EXPORT(_incref),
    ESP_ELFSYM_EXPORT(_incref_captured),
    ESP_ELFSYM_EXPORT(_invert_sign),
    ESP_ELFSYM_EXPORT(_length),
    ESP_ELFSYM_EXPORT(_leq),
    ESP_ELFSYM_EXPORT(_lt),
    ESP_ELFSYM_EXPORT(_max),
    ESP_ELFSYM_EXPORT(_min),
    ESP_ELFSYM_EXPORT(_minuseq),
    ESP_ELFSYM_EXPORT(_mod),
    ESP_ELFSYM_EXPORT(_modeq),
    ESP_ELFSYM_EXPORT(_move),
    ESP_ELFSYM_EXPORT(_muleq),
    ESP_ELFSYM_EXPORT(_mult),
    ESP_ELFSYM_EXPORT(_not),
    ESP_ELFSYM_EXPORT(_notequal),
    ESP_ELFSYM_EXPORT(_pluseq),
    ESP_ELFSYM_EXPORT(_pow),
    ESP_ELFSYM_EXPORT(_sequential_until),
    ESP_ELFSYM_EXPORT(_set),
    ESP_ELFSYM_EXPORT(_sin),
    ESP_ELFSYM_EXPORT(_sqrt),
    ESP_ELFSYM_EXPORT(_store_str),
    ESP_ELFSYM_EXPORT(_store_str_at_or_die),
    ESP_ELFSYM_EXPORT(_store_const_strs),
    ESP_ELFSYM_EXPORT(_str_decref),
    ESP_ELFSYM_EXPORT(_streq),
    ESP_ELFSYM_EXPORT(_sub),
    ESP_ELFSYM_EXPORT(_tab_decref),
    ESP_ELFSYM_EXPORT(add),
    ESP_ELFSYM_EXPORT(all),
    ESP_ELFSYM_EXPORT(count),
    ESP_ELFSYM_EXPORT(del),
    ESP_ELFSYM_EXPORT(del_tabvalue),
    ESP_ELFSYM_EXPORT(deli),
    ESP_ELFSYM_EXPORT(equal),
    ESP_ELFSYM_EXPORT(fix32_abs),
    ESP_ELFSYM_EXPORT(fix32_add),
    ESP_ELFSYM_EXPORT(fix32_ceil),
    ESP_ELFSYM_EXPORT(fix32_cos),
    ESP_ELFSYM_EXPORT(fix32_div),
    ESP_ELFSYM_EXPORT(fix32_equals),
    ESP_ELFSYM_EXPORT(fix32_flr),
    ESP_ELFSYM_EXPORT(fix32_from_bits),
    ESP_ELFSYM_EXPORT(fix32_from_float),
    ESP_ELFSYM_EXPORT(fix32_from_int16),
    ESP_ELFSYM_EXPORT(fix32_from_int8),
    ESP_ELFSYM_EXPORT(fix32_from_parts),
    ESP_ELFSYM_EXPORT(fix32_from_uint16),
    ESP_ELFSYM_EXPORT(fix32_geq),
    ESP_ELFSYM_EXPORT(fix32_gt),
    ESP_ELFSYM_EXPORT(fix32_inc),
    ESP_ELFSYM_EXPORT(fix32_invert_sign),
    ESP_ELFSYM_EXPORT(fix32_leq),
    ESP_ELFSYM_EXPORT(fix32_lt),
    ESP_ELFSYM_EXPORT(fix32_minuseq),
    ESP_ELFSYM_EXPORT(fix32_mod),
    ESP_ELFSYM_EXPORT(fix32_mul),
    ESP_ELFSYM_EXPORT(fix32_muleq),
    ESP_ELFSYM_EXPORT(fix32_pluseq),
    ESP_ELFSYM_EXPORT(fix32_pow),
    ESP_ELFSYM_EXPORT(fix32_sin),
    ESP_ELFSYM_EXPORT(fix32_sqrt),
    ESP_ELFSYM_EXPORT(fix32_sub),
    ESP_ELFSYM_EXPORT(fix32_to_bits),
    ESP_ELFSYM_EXPORT(fix32_to_float),
    ESP_ELFSYM_EXPORT(fix32_to_int32),
    ESP_ELFSYM_EXPORT(flr),
    ESP_ELFSYM_EXPORT(free_tvalue),
    ESP_ELFSYM_EXPORT(get_tabvalue),
    ESP_ELFSYM_EXPORT(getmetatable),
    ESP_ELFSYM_EXPORT(grow_table),
    ESP_ELFSYM_EXPORT(iadd_tab),
    ESP_ELFSYM_EXPORT(idiv_tab),
    ESP_ELFSYM_EXPORT(imul_tab),
    ESP_ELFSYM_EXPORT(ipairs),
    ESP_ELFSYM_EXPORT(isub_tab),
    ESP_ELFSYM_EXPORT(make_fun),
    ESP_ELFSYM_EXPORT(make_str),
    ESP_ELFSYM_EXPORT(make_table),
    ESP_ELFSYM_EXPORT(mid),
    ESP_ELFSYM_EXPORT(pairs),
    ESP_ELFSYM_EXPORT(print_bool),
    ESP_ELFSYM_EXPORT(print_fix32),
    ESP_ELFSYM_EXPORT(print_str),
    ESP_ELFSYM_EXPORT(print_tvalue),
    ESP_ELFSYM_EXPORT(print_tvalue_ptr),
    ESP_ELFSYM_EXPORT(printh_lambda),
    ESP_ELFSYM_EXPORT(rnd),
    ESP_ELFSYM_EXPORT(set_closure_arg),
    ESP_ELFSYM_EXPORT(set_tabvalue),
    ESP_ELFSYM_EXPORT(setmetatable),
    ESP_ELFSYM_EXPORT(sgn),
    ESP_ELFSYM_EXPORT(shl),
    ESP_ELFSYM_EXPORT(shr),
    ESP_ELFSYM_EXPORT(sub),
    ESP_ELFSYM_EXPORT(tostring),
    ESP_ELFSYM_EXPORT(type),
    ESP_ELFSYM_END
};

static esp_elf_t elf;
static const CartExports* exports;

bool native_cart_load(const uint8_t* image, size_t len) {
    assert(exports == NULL);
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
    const CartExports* (*entry)(void) = (const CartExports* (*)(void))elf.entry;
    exports = entry();
    TValue_t gc result = exports->lua_main((TVSlice_t){.elems = NULL, .num = 0});
    (void)result;
    return true;
}

static Func_t entry_fn(CartEntry entry) {
    assert(exports != NULL);
    switch (entry) {
        case CART_INIT:   return exports->init;
        case CART_UPDATE: return exports->update;
        case CART_UPDATE60: return exports->update60;
        case CART_DRAW:   return exports->draw;
    }
    abort();
}

bool native_cart_has(CartEntry entry) {
    return entry_fn(entry) != NULL;
}

void native_cart_call(CartEntry entry) {
    Func_t fn = entry_fn(entry);
    assert(fn != NULL);
    TValue_t gc ret = fn((TVSlice_t){.elems = NULL, .num = 0});
    (void)ret;
}
