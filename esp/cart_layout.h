#ifndef CART_LAYOUT_H
#define CART_LAYOUT_H

// Where a cart lives while it runs. Carts are linked for these fixed addresses, so an image needs no
// relocation: the firmware maps it from flash and calls it. Shared by the loader and the cart linker script.

// The firmware's vector page, mapped again here; carts reach every firmware function through its stubs.
// This is the top of IRAM0, the flash instruction window the app's own code runs from: esp_mm hands out
// addresses upward from the end of that code, so it would have to map megabytes before reaching these.
// IRAM1 and IROM0 look free, but enabling their cache buses hangs the chip (IDF's bootloader never does).
#define CART_VECTOR_VADDR 0x40380000
// Right behind the vector, so each call to a stub is a PC-relative call8 (+-512KB); IRAM0 ends at 0x40400000.
#define CART_TEXT_VADDR 0x40390000
// 448KB: all that's left of IRAM0 behind the vector, which is also as far as a call8 from a cart's last instruction
// can reach back to the stubs; a cart's code and read-only data can't grow past it without moving both windows.
#define CART_TEXT_MAX 0x70000
// The instruction bus only allows 32-bit loads, so the same image pages are also mapped on the data bus for
// strings and other byte data. This sits at the top of DROM, far above the firmware's own rodata.
#define CART_RODATA_VADDR 0x3F780000
#define CART_RODATA_MAX 0x80000
// Carts are linked so that the image fits both windows.
#define CART_IMAGE_MAX CART_TEXT_MAX

// .data and .bss; reserved from the heap for the firmware's lifetime.
#define CART_RAM_ADDR 0x3FFF4000
#define CART_RAM_SIZE 0x4000

#define CART_PAGE_SIZE 0x10000
// Images are packed back to back on these boundaries rather than a page each (scripts/cart_file.py explains how
// they run from anywhere in their page).
#define CART_IMAGE_ALIGN 0x1000
// The partition starts with two copies of the directory, a sector each. A change is written to the copy not in
// use, with the next sequence number, so losing power halfway leaves the other intact.
#define CART_DIR_SIZE 0x1000
#define CART_DIR_COPIES 2
// identifies the image format, header and CartAssets included; bumped when either changes
#define CART_MAGIC 0x33434350  // "PCC3"
#define CART_DIR_MAGIC 0x34524944  // "DIR4"
// the directory before entries named their game; a console still holding one converts it when it opens the store
#define CART_DIR3_MAGIC 0x33524944  // "DIR3"
#ifndef CART_LAYOUT_LD
// CART_ID_LEN
#include "cart_storage.h"
#endif

#ifndef CART_LAYOUT_LD
#include <stdint.h>

// At the start of every image, laid out by cart.ld.in.
typedef struct {
    uint32_t magic;
    // the vector the cart was linked against; it must match the firmware's
    uint32_t abi;
    // where in its first flash page the image starts, which its own addresses were adjusted for when it was
    // placed; the windows map whole pages
    uint32_t link_offset;
    uint32_t image_size;
    uint32_t entry;
    // the cart's CartAssets
    uint32_t assets;
    uint32_t data_offset;
    uint32_t data_size;
    uint32_t bss_start;
    uint32_t bss_size;
} cart_image_header;

// At the start of each directory copy, written by the console's installer.
typedef struct {
    uint32_t magic;
    // the copy with the higher one is current
    uint32_t seq;
    uint32_t count;
    // CRC-32 (zlib's) of the entries; a copy that doesn't match was cut short
    uint32_t crc;
} cart_dir_header;

// A cart file: where it starts in the partition, on a CART_IMAGE_ALIGN boundary, and its whole length. Placing it
// adjusts its addresses, so source_crc is the CRC-32 of the file as it was built, which catalogues list.
typedef struct {
    char id[CART_ID_LEN];
    // the id of the cart its game starts from
    char game[CART_ID_LEN];
    uint32_t offset;
    uint32_t size;
    uint32_t source_crc;
} cart_dir_entry;

// an entry of a DIR3 directory: the same but for the game, which was every cart's own
typedef struct {
    char id[CART_ID_LEN];
    uint32_t offset;
    uint32_t size;
    uint32_t source_crc;
} cart_dir3_entry;
#endif

#endif
