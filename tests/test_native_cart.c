#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "src/main.c"
#include "random_input.h"

// Runs one statically linked cart headless for many frames with scripted input, under ASan/UBSan.
// Live object counts may grow with game state, but a reference count that keeps growing is a leak:
// every unreleased reference to a shared value adds one per frame.

#define FRAMES 3000
#define REFCOUNT_LIMIT 1000

// a frame is one flip(), so carts that run their own flip() loops in their top-level code are covered too
static uint32_t frame;

void gfx_flip() {
    uint16_t max_ref = rt_debug_max_refcount();
    if (frame % 500 == 0 || max_ref >= REFCOUNT_LIMIT) {
        printf("frame %4u: tables %4u  strings %4u  closures %4u  max refcount %u\n", frame,
               rt_debug_tables_used(), rt_debug_strings_used(), rt_debug_closures_used(), max_ref);
    }
    assert(max_ref < REFCOUNT_LIMIT);
}

bool handle_input() {
    uint8_t previous[BUTTON_COUNT];
    memcpy(previous, buttons, sizeof(previous));
    frame++;
    if (frame >= FRAMES) {
        printf("ok\n");
        exit(0);
    }
    random_input(frame, buttons);

    for (uint8_t i = 0; i < BUTTON_COUNT; i++) {
        buttons_frame[i] = buttons[i] && !previous[i];
    }
    return false;
}

static const GameCart* find_cart(const char* id) {
    assert(cart_catalogue_init());
    for (uint16_t i = 0; i < cart_count(); i++) {
        if (strcmp(cart_at(i)->id, id) == 0) return cart_at(i);
    }
    printf("cart %s is not in the game data\n", id);
    abort();
}

int main() {
    // the report must survive an abort
    setvbuf(stdout, NULL, _IONBF, 0);
    engine_init();
    settings_load();
    const GameCart* cart = find_cart(CART_ID);
    printf("running %s for %d frames\n", CART_ID, FRAMES);
    // run() and load() come back here and start a cart; the frames keep counting
    handoff_select(cart);
    CartEnd end = (CartEnd)setjmp(cart_end_jump);
    if (end != CART_RUNNING) cart_stop();
    // leaving for the console's menu starts the cart over, as the harness has no menu
    if (end == CART_EXIT) handoff_select(cart);
    // flip() paces frames with the backend clock, which in tests only advances by these delays; without them
    // time() would stand still. Top-level code that loops on flip() runs at 30fps, like pico-8.
    fps = 30;
    ms_delay = 1000 / fps;
    assert(cart_start().started);
    fps = native_cart_has(CART_UPDATE60) ? 60 : 30;
    ms_delay = 1000 / fps;

    // handle_input() ends the run
    while (true) {
        // pico-8 counts a frame's time from its start, so even the first _update sees time() > 0; flip() then
        // finds the frame's time already spent
        delay(ms_delay);
        if (native_cart_has(CART_UPDATE)) native_cart_call(CART_UPDATE);
        if (native_cart_has(CART_UPDATE60)) native_cart_call(CART_UPDATE60);
        if (native_cart_has(CART_DRAW)) native_cart_call(CART_DRAW);
        flip();
    }
}
