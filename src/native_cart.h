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

#include "cart_assets.h"

#define CART_ID_MAX 31

// A cart this console has: what the menu, load() and the loader need to know about it without running it.
typedef struct {
    // the backend's name for its code and image
    char id[CART_ID_MAX + 1];
    // the id of the cart its game starts from; the menu lists a game by that cart, and its other carts are only
    // there for load()
    char game[CART_ID_MAX + 1];
    char name[CART_NAME_MAX + 1];
    char author[CART_AUTHOR_MAX + 1];
    char version[CART_VERSION_MAX + 1];
    char filename[CART_FILENAME_MAX + 1];
    uint16_t section_len[CART_SECTION_COUNT];
    // built against this firmware's console API; outdated carts are listed but don't run
    bool runnable;
} GameCart;

// Finds the carts, at boot and again when they changed; false when there's nowhere to find them. Holding on
// to a GameCart across a call is not allowed.
bool cart_catalogue_init(void);
// whether carts were installed or removed since the last call
bool cart_catalogue_changed(void);
// the carts, in the order the menu lists them
uint16_t cart_count(void);
const GameCart* cart_at(uint16_t i);
// the first len bytes of a cart's section, zeros past the section's end
void cart_section_read(const GameCart* cart, CartSectionKind kind, uint8_t* dst, uint16_t len);

// Loads the cart's native code and runs its top-level code. Returns false if it can't be loaded.
bool native_cart_load(const GameCart* cart);
// drops the loaded cart and everything its runtime held, so another (or the same) cart can be loaded
void native_cart_unload(void);
bool native_cart_has(CartEntry entry);
void native_cart_call(CartEntry entry);

#if defined(ESP_BACKEND)
// the loaded cart, and how far into its flash page it's mapped: its ELF's addresses are lower by that much. The id
// is empty when no cart is loaded.
typedef struct {
    char id[CART_ID_MAX + 1];
    uint32_t page_offset;
    // which load since boot this is, as native_cart_generation counts them
    uint32_t generation;
} CartMapping;
CartMapping native_cart_mapping(void);
// carts loaded since boot: the profiler tags its samples with it, as a profile can span a load() that maps another
// cart's code at the same addresses
extern volatile uint32_t native_cart_generation;
#endif

#endif
