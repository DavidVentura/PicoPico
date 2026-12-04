#ifndef CART_STORE_H
#define CART_STORE_H
#include <stdbool.h>
#include <stdint.h>
#include "esp_partition.h"
#include "cart_layout.h"
#include "cart_storage.h"

// The carts partition as a store of cart files (scripts/cart_file.py): carts can be installed and removed
// while the console runs, and the directory tells where each is.

// Finds the partition and its current directory; false when there is no store to open.
bool cart_store_open(void);
const esp_partition_t* cart_store_partition(void);

// A copy of the current directory's entries, which the caller frees; its count in *count.
cart_dir_entry* cart_store_entries(uint32_t* count);

// Places the cart file in a free gap, adjusting it in `file` for where it lands, and makes it the cart with
// this id, part of `game`, replacing any before it. Where it went in *offset.
CartInstallResult cart_store_install(const char* id, const char* game, uint8_t* file, uint32_t size, uint32_t* offset);

#endif
