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

// Relocates a natively compiled cart image and runs its top-level code. Returns false if the image can't be loaded.
bool native_cart_load(const uint8_t* image, size_t len);
bool native_cart_has(CartEntry entry);
void native_cart_call(CartEntry entry);

#endif
