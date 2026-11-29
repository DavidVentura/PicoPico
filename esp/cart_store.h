#ifndef CART_STORE_H
#define CART_STORE_H
#include <stdbool.h>
#include <stdint.h>
#include "esp_partition.h"
#include "cart_layout.h"

// The carts partition as a store of cart files (scripts/cart_file.py): carts can be installed and removed
// while the console runs, and the directory tells where each is.

// Finds the partition and its current directory; false when there is no store to open.
bool cart_store_open(void);
const esp_partition_t* cart_store_partition(void);

// A copy of the current directory's entries, which the caller frees; its count in *count.
cart_dir_entry* cart_store_entries(uint32_t* count);

typedef enum {
    INSTALL_OK,
    INSTALL_NOT_A_CART,         // not a cart file, or one cut short
    INSTALL_OUTDATED,           // built against another firmware's console API
    INSTALL_NO_SPACE,           // no gap it fits in
    INSTALL_DIRECTORY_FULL,
    INSTALL_FLASH_FAILED,
} CartInstallResult;

const char* cart_install_result_text(CartInstallResult result);

// Places the cart file in a free gap, adjusting it in `file` for where it lands, and makes it the cart with
// this id, replacing any before it. Where it went in *offset.
CartInstallResult cart_store_install(const char* id, uint8_t* file, uint32_t size, uint32_t* offset);
typedef enum { REMOVE_OK, REMOVE_NOT_FOUND, REMOVE_FLASH_FAILED } CartRemoveResult;
CartRemoveResult cart_store_remove(const char* id);

// zlib's CRC-32, which the directory and the console's file transfers are checked with
uint32_t cart_store_crc32(const uint8_t* data, size_t len);

// Whether the store changed since the last call, so the catalogue can be read again.
bool cart_store_take_changed(void);

#endif
