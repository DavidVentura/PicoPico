#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "src/main.c"

// Runs one statically linked cart headless for many frames with scripted input, under ASan/UBSan.
// Live object counts may grow with game state, but a reference count that keeps growing is a leak:
// every unreleased reference to a shared value adds one per frame.

#define FRAMES 3000
#define REFCOUNT_LIMIT 1000

static uint32_t frame;
static uint32_t input_polls;
static uint32_t input_state = 12345;

// deterministic input: hold random d-pad directions, and tap X and O regularly to start/restart games;
// driven by input polls rather than harness frames, since carts may run their own flip() loops
bool handle_input() {
    uint8_t previous[6];
    memcpy(previous, buttons, sizeof(previous));
    input_polls++;

    input_state = input_state * 1103515245 + 12345;
    uint8_t dpad = (input_state >> 16) % 5; // 4 = no direction
    for (uint8_t i = 0; i < 4; i++) {
        buttons[i] = (dpad == i);
    }
    buttons[4] = (input_polls % 120) >= 60 && (input_polls % 120) < 62;
    buttons[5] = (input_polls % 90) < 2;

    for (uint8_t i = 0; i < 6; i++) {
        buttons_frame[i] = buttons[i] && !previous[i];
    }
    return false;
}

static GameCart* find_cart(const char* name) {
    for (size_t i = 0; i < sizeof(carts) / sizeof(carts[0]); i++) {
        if (strlen(name) == carts[i]->name_len && strncmp(carts[i]->name, name, carts[i]->name_len) == 0) return carts[i];
    }
    printf("cart %s is not in the game data\n", name);
    abort();
}

int main() {
    // the report must survive an abort
    setvbuf(stdout, NULL, _IONBF, 0);
    engine_init();
    GameCart* cart = find_cart(CART_NAME);
    printf("running %s for %d frames\n", CART_NAME, FRAMES);
    cartParser(cart);
    assert(native_cart_load(cart->elf_start, cart->elf_end - cart->elf_start));
    if (native_cart_has(CART_INIT)) native_cart_call(CART_INIT);

    for (frame = 0; frame < FRAMES; frame++) {
        if (native_cart_has(CART_UPDATE)) native_cart_call(CART_UPDATE);
        if (native_cart_has(CART_UPDATE60)) native_cart_call(CART_UPDATE60);
        if (native_cart_has(CART_DRAW)) native_cart_call(CART_DRAW);
        flip();

        uint16_t max_ref = rt_debug_max_refcount();
        if (frame % 500 == 0 || max_ref >= REFCOUNT_LIMIT) {
            printf("frame %4u: tables %4u  strings %4u  closures %4u  max refcount %u\n", frame,
                   rt_debug_tables_used(), rt_debug_strings_used(), rt_debug_closures_used(), max_ref);
        }
        assert(max_ref < REFCOUNT_LIMIT);
    }
    printf("ok\n");
    return 0;
}
