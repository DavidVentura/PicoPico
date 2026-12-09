#ifndef CART_STORE_H
#define CART_STORE_H
#include <stdbool.h>
#include <stdint.h>
#include "esp_partition.h"
#include "cart_layout.h"
#include "cart_storage.h"

// The carts partition as a store of cart files (scripts/cart_file.py): carts can be installed and removed
// while the console runs, and the slots tell where each is (cart_layout.h).

// Finds the partition and its current slots; false when there is no store to open.
bool cart_store_open(void);
const esp_partition_t* cart_store_partition(void);

// Where the installed carts' preambles are in the partition, which the caller frees; their count in *count.
uint32_t* cart_store_offsets(uint32_t* count);
// The preamble of the cart stored at this offset.
void cart_store_preamble(uint32_t offset, cart_preamble* out);

// Places the cart file in a free gap, adjusting it in `file` for where it lands, and makes it the cart with
// this id, part of `game`, replacing any before it. Where its preamble went in *offset.
CartInstallResult cart_store_install(const char* id, const char* game, uint8_t* file, uint32_t size, uint32_t* offset);

#endif
