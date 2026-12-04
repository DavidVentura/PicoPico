#ifndef CART_STORAGE_H
#define CART_STORAGE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Where a console keeps the carts it installed, as the store and the catalogue see it: the ESP's carts partition
// (esp/cart_store.c), a directory on a PC (src/cart_store_host.c).

// an id and its NUL
#define CART_ID_LEN 32

typedef struct {
    char id[CART_ID_LEN];
    // the game it's part of, named by the id of the cart the game starts from; a game of one cart is that cart's
    char game[CART_ID_LEN];
    uint32_t size;
    // zlib's CRC-32 of the file as the catalogue had it, before installing changed anything in it
    uint32_t source_crc;
} CartStoreEntry;

// the installed carts, which the caller frees; their count in *count
CartStoreEntry* cart_store_list(uint32_t* count);
uint32_t cart_store_capacity(void);
// a cart file about to be installed: the part of it mapped to run (image_size) bounds where it can go
typedef struct {
    const char* id;
    uint32_t size;
    uint32_t image_size;
} CartPlacement;
// whether the files, installed one after another in this order, each have a place to go; a cart one of them
// replaces still takes its own until the new one is in
bool cart_store_fits(const CartPlacement* carts, uint32_t count);

typedef enum {
    INSTALL_OK,
    INSTALL_NOT_A_CART,         // not a cart file, or one cut short
    INSTALL_OUTDATED,           // built against another firmware's console API
    INSTALL_NO_SPACE,           // no gap it fits in
    INSTALL_DIRECTORY_FULL,
    INSTALL_WRITE_FAILED,
} CartInstallResult;

const char* cart_install_result_text(CartInstallResult result);
// makes the file the cart with this id, part of `game`, replacing any before it; the store may change `file` while
// placing it
CartInstallResult cart_store_add(const char* id, const char* game, uint8_t* file, uint32_t size);

typedef enum { REMOVE_OK, REMOVE_NOT_FOUND, REMOVE_WRITE_FAILED } CartRemoveResult;
// takes out every cart of the game at once, so no part of it is left behind without the rest
CartRemoveResult cart_store_remove_game(const char* game);

uint32_t cart_store_crc32(const uint8_t* data, size_t len);
// whether the store changed since the last call, so the cart list can be read again
bool cart_store_take_changed(void);
// the ABI a cart must be built for to run on this console, which names its directory in the catalogue
uint32_t cart_store_abi(void);

// for downloads and covers: big, short-lived buffers, which on the ESP go to PSRAM
void* bulk_alloc(size_t size);
// inflates a zlib stream that must fill out exactly
bool inflate_exact(const uint8_t* packed, size_t packed_len, uint8_t* out, size_t len);

#endif
