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
// Carts are packed back to back on these boundaries, the flash's erase sectors, rather than a page each
// (scripts/cart_file.py explains how they run from anywhere in their page): each owns its sectors, so installing
// one erases nothing of another.
#define CART_IMAGE_ALIGN 0x1000
// A stored cart is its preamble, then its file. The preamble's size keeps the image as aligned in its sector as
// anything the linker lays out in it asks.
#define CART_PREAMBLE_SIZE 0x200
// The partition starts with two sectors of slots, the current one being the one with the higher sequence number.
// A slot is where an installed cart starts, written into erased flash, so installing and removing never erase it:
// installing writes a slot's place, then commits it; removing clears its state. Once the slots run out, the live
// ones are copied into the other sector with the next sequence number, and its header written last.
#define CART_SLOT_SECTORS 2
// identifies the cart file format, header, CartAssets and listing included; bumped when any changes
#define CART_MAGIC 0x35434350  // "PCC5"
#define CART_SLOTS_MAGIC 0x31544c53  // "SLT1"
#define CART_PREAMBLE_MAGIC 0x31525043  // "CPR1"
#ifndef CART_LAYOUT_LD
// CART_ID_LEN
#include "cart_storage.h"
#include "cart_assets.h"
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

// At the start of each slot sector, written once the sector's slots are.
typedef struct {
    uint32_t magic;
    uint32_t seq;
} cart_slots_header;

// A slot's state, which only ever loses bits: erased, then committed once its place is written, then cleared when
// the cart is removed. Anything else is a write that power was lost in the middle of, so no cart.
#define CART_SLOT_ERASED 0xffff
#define CART_SLOT_LIVE 0x00ff
#define CART_SLOT_CLEARED 0x0000

typedef struct {
    // where the cart starts, in CART_IMAGE_ALIGN sectors from the partition's start
    uint16_t sector;
    uint16_t state;
} cart_slot;

#define CART_SLOTS_PER_SECTOR ((CART_IMAGE_ALIGN - sizeof(cart_slots_header)) / sizeof(cart_slot))

// In front of each stored cart: what the store and the menu need of it, in one read. Placing the cart adjusts its
// file, so source_crc is the CRC-32 of the file as it was built, which catalogues list. The listing's section
// offsets are from the preamble's start.
typedef struct {
    uint32_t magic;
    char id[CART_ID_LEN];
    // the id of the cart its game starts from
    char game[CART_ID_LEN];
    uint32_t size;
    uint32_t source_crc;
    uint32_t abi;
    CartListing listing;
} cart_preamble;
_Static_assert(sizeof(cart_preamble) <= CART_PREAMBLE_SIZE, "the preamble fits in front of the image");

#endif

#endif
