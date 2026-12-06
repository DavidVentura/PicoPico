#ifndef CART_ASSETS_H
#define CART_ASSETS_H
#include <stdint.h>

// A cart's own data, compiled into its image next to its code (scripts/compile_native_carts.py), so a cart is
// one self-contained file. Sections are in pico-8's memory layout, stored as zlib streams: they're mostly runs
// and repeats, and decoding a few KB when a cart starts is quick. A short one reads as zeros past its end.

#define CART_NAME_MAX 32
#define CART_AUTHOR_MAX 32
#define CART_VERSION_MAX 16
#define CART_FILENAME_MAX 64

typedef struct {
    // a zlib stream of packed_len bytes that inflates to len
    const uint8_t* data;
    uint16_t packed_len;
    uint16_t len;
} CartSection;

typedef enum {
    CART_GFX,       // the sprite sheet, two pixels to a byte; its second half is also the map's bottom half
    CART_GFF,       // sprite flags
    CART_MAP,       // the map's top half
    CART_SOUND,     // music patterns and sfx, from 0x3100
    CART_LABEL,     // the cartridge picture the menu shows, two pixels to a byte
    CART_SECTION_COUNT,
} CartSectionKind;

typedef struct {
    // what the menu shows: the game's name, by whom and which version of it, P8SCII; author and version are empty
    // for a cart that doesn't say
    const char* name;
    const char* author;
    const char* version;
    // what load(), reload() and ls() call it
    const char* filename;
    CartSection sections[CART_SECTION_COUNT];
} CartAssets;

#endif
