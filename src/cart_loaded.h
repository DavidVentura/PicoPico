#ifndef CART_LOADED_H
#define CART_LOADED_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// A cart for a console that loads carts into RAM, as scripts/cart_file.py --loaded makes it: this header, its
// listing, the image, then the words to relocate and the imports to fill in.

#include "cart_assets.h"
#include "cart_storage.h"

#define CART_LOADED_MAGIC 0x334C4350  // "PCL3"

typedef struct {
    uint32_t magic;
    // the console API it was built for (scripts/cart_vector.py), which also names the machine
    uint32_t abi;
    // always 0: an ESP cart's link_offset, kept so image_size is where an ESP cart has it
    uint32_t unused;
    uint32_t image_size;
    // the image and its zeroed bss
    uint32_t memory_size;
    // the image offset of cart_exports
    uint32_t entry;
    uint32_t word_count;
    uint32_t import_count;
} CartLoadedHeader;


_Static_assert(sizeof(CartLoadedHeader) == 32, "scripts/cart_file.py writes the header as 8 words");
#define CART_LOADED_IMAGE_AT (sizeof(CartLoadedHeader) + sizeof(CartListing))

// An installed cart as the store's index has it, so the menu lists it without opening its file; the listing's
// section offsets are from the start of the cart's file
typedef struct {
    CartStoreEntry entry;
    uint32_t abi;
    CartListing listing;
} CartLoadedStored;

// the installed carts, which the caller frees; their count in *count
CartLoadedStored* cart_store_list_loaded(uint32_t* count);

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

// An installed cart's file, opened for reading parts of it: listing carts needs only a few fields of each, and a
// whole file read from a 3DS's SD card for each took most of booting. NULL if it can't be opened, otherwise its
// size is set; the store keeps the files.
typedef struct CartStoreFile CartStoreFile;
CartStoreFile* cart_store_file_open(const char* id, uint32_t* size);
// false when the file doesn't have `len` bytes at `offset`
bool cart_store_file_read(CartStoreFile* file, uint32_t offset, void* dst, uint32_t len);
void cart_store_file_close(CartStoreFile* file);

#endif
