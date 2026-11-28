#include <assert.h>
#include <stdint.h>
#include "src/pico8.h"
#include "src/main.c"
#include "tests/test_utils.c"

bool handle_input() {
    static uint8_t queryCounter = 0;
    return queryCounter++ == 5; // wants to quit
}

void test_hello_world() {
    uint8_t cart_idx = cart_index("hello_world_p8");
    assert(cart_idx != 255);
    cartParser(carts[cart_idx]);
    assert(cart_start(CART_RUNTIME_LUA, carts[cart_idx]));
    if (cart_has(CART_RUNTIME_LUA, CART_INIT))   cart_call(CART_RUNTIME_LUA, CART_INIT);
    if (cart_has(CART_RUNTIME_LUA, CART_UPDATE)) cart_call(CART_RUNTIME_LUA, CART_UPDATE);
    if (cart_has(CART_RUNTIME_LUA, CART_DRAW))   cart_call(CART_RUNTIME_LUA, CART_DRAW);
    flip();
    assert(compare_buffer("../tests/data/hello_world.bin", frontbuffer, sizeof(frontbuffer)));
}

int main() {
    engine_init();
    test_hello_world();
    return 0;
}
