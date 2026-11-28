#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include "src/main.c"

// Runs the statically linked cart headless for many frames with scripted input, under ASan/UBSan.
// Live object counts may grow with game state, but a reference count that keeps growing is a leak:
// every unreleased reference to a shared value (string constants, tables kept alive) adds one per frame.

extern TArena_t _tables;
extern SArena_t _strings;
extern FArena_t _funcs;

#define FRAMES 3000
#define REFCOUNT_LIMIT 100

static uint32_t frame;
static uint32_t input_state = 12345;

// deterministic input: hold random d-pad directions, and tap X regularly to start/restart the game
bool handle_input() {
    uint8_t previous[6];
    memcpy(previous, buttons, sizeof(previous));

    input_state = input_state * 1103515245 + 12345;
    uint8_t dpad = (input_state >> 16) % 5; // 4 = no direction
    for (uint8_t i = 0; i < 4; i++) {
        buttons[i] = (dpad == i);
    }
    buttons[4] = 0;
    buttons[5] = (frame % 90) < 2;

    for (uint8_t i = 0; i < 6; i++) {
        buttons_frame[i] = buttons[i] && !previous[i];
    }
    return false;
}

static uint16_t max_string_refcount(uint16_t* idx) {
    uint16_t max = 0;
    for (uint16_t i = 0; i < _strings.len; i++) {
        if (_strings.strings[i].refcount > max) {
            max = _strings.strings[i].refcount;
            *idx = i;
        }
    }
    return max;
}

static uint16_t max_table_refcount(uint16_t* idx) {
    uint16_t max = 0;
    for (uint16_t i = 0; i < _tables.len; i++) {
        if (_tables.tables[i].refcount > max) {
            max = _tables.tables[i].refcount;
            *idx = i;
        }
    }
    return max;
}

static uint16_t live_funcs(void) {
    uint16_t live = 0;
    for (uint16_t i = 0; i < _funcs.len; i++) {
        if (_funcs.funcs[i].fun != NULL) live++;
    }
    return live;
}

int main() {
    // the report must survive an assertion failure
    setvbuf(stdout, NULL, _IONBF, 0);
    srand(1);
    engine_init();
    GameCart* cart = carts[0];
    printf("running %.*s for %d frames\n", cart->name_len, cart->name, FRAMES);
    cartParser(cart);
    assert(native_cart_load(cart->elf_start, cart->elf_end - cart->elf_start));
    if (native_cart_has(CART_INIT)) native_cart_call(CART_INIT);

    bool call_update = native_cart_has(CART_UPDATE);
    bool call_update60 = native_cart_has(CART_UPDATE60);
    bool call_draw = native_cart_has(CART_DRAW);

    for (frame = 0; frame < FRAMES; frame++) {
        if (call_update) native_cart_call(CART_UPDATE);
        if (call_update60) native_cart_call(CART_UPDATE60);
        if (call_draw) native_cart_call(CART_DRAW);
        flip();

        uint16_t str_idx = 0, tab_idx = 0;
        uint16_t str_ref = max_string_refcount(&str_idx);
        uint16_t tab_ref = max_table_refcount(&tab_idx);
        if (frame % 250 == 0 || str_ref >= REFCOUNT_LIMIT || tab_ref >= REFCOUNT_LIMIT) {
            printf("frame %4u: tables %3d (max ref %3u @%u)  strings %3d (max ref %3u @%u '%.*s')  funcs %3u\n",
                   frame, __internal_debug_tables_used().num.i, tab_ref, tab_idx,
                   __internal_debug_str_used().num.i, str_ref, str_idx,
                   _strings.strings[str_idx].len, _strings.strings[str_idx].data, live_funcs());
        }
        assert(str_ref < REFCOUNT_LIMIT);
        assert(tab_ref < REFCOUNT_LIMIT);
    }
    printf("ok\n");
    return 0;
}
