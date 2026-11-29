#ifndef NATIVE_CART_STATIC_H
#define NATIVE_CART_STATIC_H
#include <stddef.h>
#include "cart.h"
#include "cart_assets.h"

// The carts linked into a host executable; the build generates the table (native_carts.cmake).
typedef struct {
    const char* id;
    const rt_cart* (*exports)(void);
    const CartAssets* assets;
} StaticCart;

extern const StaticCart static_carts[];
extern const size_t static_cart_count;

#endif
