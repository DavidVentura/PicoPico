#ifndef CART_LOADED_H
#define CART_LOADED_H
#include <stddef.h>
#include <stdint.h>

// A cart for a console that loads carts into RAM, as scripts/cart_file.py --loaded makes it: this header, the
// image, then the words to relocate and the imports to fill in.

#define CART_LOADED_MAGIC 0x324C4350  // "PCL2"

typedef struct {
    uint32_t magic;
    // the console API it was built for (scripts/cart_vector.py), which also names the machine
    uint32_t abi;
    // always 0: an ESP cart's link_offset, kept so image_size is where an ESP cart has it
    uint32_t unused;
    uint32_t image_size;
    // the image and its zeroed bss
    uint32_t memory_size;
    // image offsets of cart_exports and cart_assets
    uint32_t entry;
    uint32_t assets;
    uint32_t word_count;
    uint32_t import_count;
} CartLoadedHeader;

// the console functions a loaded cart's imports index, in scripts/cart_vector.py's order; generated per build
extern const uint32_t cart_abi;
extern const void* const cart_imports[];
extern const uint32_t cart_import_count;

// The memory a loaded cart runs from, which the console gives as its machine allows: cart_code_alloc gives it
// zeroed and writable, cart_code_ready makes it runnable too once the image is in it and relocated (a cart's data
// is in the same memory, so it stays writable), and cart_code_free gives it back. NULL when there's none to give.
uint8_t* cart_code_alloc(size_t size);
void cart_code_ready(uint8_t* memory, size_t size);
void cart_code_free(uint8_t* memory, size_t size);

// an installed cart's file, which the caller frees, or NULL if it can't be read; the store keeps the files
uint8_t* cart_store_read(const char* id, uint32_t* size);

#endif
