#ifndef NATIVE_CART_H
#define NATIVE_CART_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    CART_INIT,
    CART_UPDATE,
    CART_UPDATE60,
    CART_DRAW,
} CartEntry;

// Loads the natively compiled cart with this id and runs its top-level code. Returns false if it can't be loaded.
bool native_cart_load(const char* id);
// drops the loaded cart and everything its runtime held, so another (or the same) cart can be loaded
void native_cart_unload(void);
bool native_cart_has(CartEntry entry);
void native_cart_call(CartEntry entry);

#endif
