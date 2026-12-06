#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "native_cart.h"
#include "native_cart_static.h"
#include "rt.h"

// Host builds link carts' compiled C straight into the executable, so there is no image to load: their
// runtime and console references resolve at link time. Each cart's entry point is renamed after its id
// (native_carts.cmake), so several carts can share an executable.

static const rt_cart* cart;
static GameCart* catalogue;

bool cart_catalogue_init(void) {
    catalogue = calloc(static_cart_count, sizeof(GameCart));
    assert(catalogue != NULL);
    for (size_t i = 0; i < static_cart_count; i++) {
        const StaticCart* s = &static_carts[i];
        GameCart* c = &catalogue[i];
        snprintf(c->id, sizeof(c->id), "%s", s->id);
        // linked in, a cart has nothing to be installed with; each is started by its id, a game of its own
        snprintf(c->game, sizeof(c->game), "%s", s->id);
        snprintf(c->name, sizeof(c->name), "%s", s->assets->name);
        snprintf(c->author, sizeof(c->author), "%s", s->assets->author);
        snprintf(c->version, sizeof(c->version), "%s", s->assets->version);
        snprintf(c->filename, sizeof(c->filename), "%s", s->assets->filename);
        for (uint8_t k = 0; k < CART_SECTION_COUNT; k++) c->section_len[k] = s->assets->sections[k].len;
        // linked against these very headers
        c->runnable = true;
    }
    return true;
}

// the carts linked in are all there is
bool cart_catalogue_changed(void) {
    return false;
}

uint16_t cart_count(void) {
    return static_cart_count;
}

const GameCart* cart_at(uint16_t i) {
    assert(i < static_cart_count);
    return &catalogue[i];
}

static const StaticCart* static_cart_of(const GameCart* c) {
    size_t i = c - catalogue;
    assert(i < static_cart_count);
    return &static_carts[i];
}

void cart_section_read(const GameCart* c, CartSectionKind kind, uint8_t* dst, uint16_t len) {
    const CartSection* section = &static_cart_of(c)->assets->sections[kind];
    uint16_t n = len < section->len ? len : section->len;
    // a section that fits inflates straight into place; a longer one, which pico-8 cuts short, through a copy
    bool fits = n == section->len;
    uint8_t* whole = fits ? dst : malloc(section->len);
    assert(whole != NULL);
    if (section->len > 0) {
        uLongf inflated = section->len;
        int result = uncompress(whole, &inflated, section->data, section->packed_len);
        assert(result == Z_OK && inflated == section->len);
    }
    if (!fits) {
        memcpy(dst, whole, n);
        free(whole);
    }
    memset(dst + n, 0, len - n);
}

bool native_cart_load(const GameCart* c) {
    if (cart != NULL) {
        printf("a cart is already loaded\n");
        return false;
    }
    cart = static_cart_of(c)->exports();
    cart->run_main();
    return true;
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
