#include <stdio.h>
#include <string.h>
#include "native_cart.h"
#include "native_cart_static.h"
#include "rt.h"

// Host builds link carts' compiled C straight into the executable, so there is no image to load: their
// runtime and console references resolve at link time. Each cart's entry point is renamed after its id
// (native_carts.cmake), so several carts can share an executable.

static const rt_cart* cart;

bool native_cart_load(const char* id) {
    if (cart != NULL) {
        printf("a cart is already loaded\n");
        return false;
    }
    for (size_t i = 0; i < static_cart_count; i++) {
        if (strcmp(static_carts[i].id, id) != 0) continue;
        cart = static_carts[i].exports();
        cart->run_main();
        return true;
    }
    printf("cart %s is not linked into this executable\n", id);
    return false;
}

void native_cart_unload(void) {
    rt_reset();
    cart = NULL;
}

bool native_cart_has(CartEntry entry) {
    return cart->has_entry(entry);
}

void native_cart_call(CartEntry entry) {
    cart->call_entry(entry);
}
