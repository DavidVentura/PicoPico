#include <assert.h>
#include "native_cart.h"
#include "cart.h"

// Host builds link the cart's compiled C straight into the executable, so there is no image to
// relocate: its runtime and console references resolve at link time. One cart per executable.

const rt_cart* cart_exports(void);
static const rt_cart* cart;

bool native_cart_load(const uint8_t* image, size_t len) {
    assert(image == NULL && len == 0);
    assert(cart == NULL);
    cart = cart_exports();
    cart->run_main();
    return true;
}

bool native_cart_has(CartEntry entry) {
    return cart->has_entry(entry);
}

void native_cart_call(CartEntry entry) {
    cart->call_entry(entry);
}
