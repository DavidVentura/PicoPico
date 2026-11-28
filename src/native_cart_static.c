#include <assert.h>
#include "native_cart.h"
#include "native_cart_api.h"

// Host builds link the cart's compiled C straight into the executable, so there is no image to
// relocate: the cart's console API references resolve against cart_api_* at link time.
// This means one cart per executable, which is all the host test harness needs.

static const CartExports* exports;

bool native_cart_load(const uint8_t* image, size_t len) {
    assert(image == NULL && len == 0);
    assert(exports == NULL);
    exports = cart_exports();
    TValue_t gc result = exports->lua_main((TVSlice_t){.elems = NULL, .num = 0});
    (void)result;
    return true;
}

static Func_t entry_fn(CartEntry entry) {
    assert(exports != NULL);
    switch (entry) {
        case CART_INIT:     return exports->init;
        case CART_UPDATE:   return exports->update;
        case CART_UPDATE60: return exports->update60;
        case CART_DRAW:     return exports->draw;
    }
    abort();
}

bool native_cart_has(CartEntry entry) {
    return entry_fn(entry) != NULL;
}

void native_cart_call(CartEntry entry) {
    Func_t fn = entry_fn(entry);
    assert(fn != NULL);
    TValue_t gc result = fn((TVSlice_t){.elems = NULL, .num = 0});
    (void)result;
}
