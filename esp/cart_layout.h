#ifndef CART_LAYOUT_H
#define CART_LAYOUT_H

// Where a cart lives while it runs. Carts are linked for fixed addresses, each chip's own (cart_windows.h), so an
// image needs no relocation: the firmware maps it from flash and calls it. Shared by the loader, the installer and
// the cart linker script.

// 448KB of code and read-only data: the rest of the 512KB a call8 from a cart's last instruction can reach back to
// the vector's stubs in the page in front of it; a cart can't grow past it without moving both windows. Carts are
// linked so that the image fits both windows.
#define CART_IMAGE_MAX 0x70000

// .data and .bss, at the chip's CART_RAM_ADDR.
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
#define CART_MAGIC 0x34434350  // "PCC4"
#define CART_DIR_MAGIC 0x34524944  // "DIR4"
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
    char id[CART_ID_LEN] __attribute__((nonstring));
    // the id of the cart its game starts from
    char game[CART_ID_LEN] __attribute__((nonstring));
    uint32_t offset;
    uint32_t size;
    uint32_t source_crc;
} cart_dir_entry;

#endif

#endif
