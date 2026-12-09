#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cart_store.h"

// The ESP's cart store (esp/cart_store.c) over a carts partition in memory: a store in another format being no
// store, games going in and out whole, whether a game fits judged by where its carts would go rather than by how
// much room there is in all, the slots compacted once they run out, and what power lost halfway through a slot's
// write or an install leaves.

#define PARTITION_SIZE 0x40000
// room for a cart in every slot
#define LARGE_PARTITION_SIZE 0x410000
#define FILES_START (CART_IMAGE_ALIGN * CART_SLOT_SECTORS)
#define RELOC_MAGIC 0x324C4552

const uint32_t cart_vector[] = {0x5eed1234};

static uint8_t flash[LARGE_PARTITION_SIZE];
static esp_partition_t partition = {.address = 0x150000, .size = PARTITION_SIZE};
static uint32_t slot_sector_erases;

const esp_partition_t* esp_partition_find_first(esp_partition_type_t type, int subtype, const char* label) {
    assert(type == ESP_PARTITION_TYPE_DATA && strcmp(label, "carts") == 0);
    return &partition;
}

esp_err_t esp_partition_read(const esp_partition_t* p, size_t offset, void* dst, size_t size) {
    assert(p == &partition && offset + size <= partition.size);
    memcpy(dst, flash + offset, size);
    return ESP_OK;
}

// as flash does it: a write only clears bits, so writing where nothing was erased shows
esp_err_t esp_partition_write(const esp_partition_t* p, size_t offset, const void* src, size_t size) {
    assert(p == &partition && offset + size <= partition.size);
    for (size_t i = 0; i < size; i++) flash[offset + i] &= ((const uint8_t*)src)[i];
    return ESP_OK;
}

esp_err_t esp_partition_erase_range(const esp_partition_t* p, size_t offset, size_t size) {
    assert(p == &partition && offset % 0x1000 == 0 && size % 0x1000 == 0 && offset + size <= partition.size);
    if (offset < FILES_START) slot_sector_erases++;
    memset(flash + offset, 0xff, size);
    return ESP_OK;
}

// the file size of a cart that takes this many sectors with its preamble
static uint32_t taking(uint32_t sectors) {
    return sectors * CART_IMAGE_ALIGN - CART_PREAMBLE_SIZE;
}

// a cart file of this size that the store takes: a header, an image, no fixups and a listing
static uint8_t* cart_file(uint32_t size) {
    uint32_t image_size = size - 12 - sizeof(CartListing);
    uint32_t* file = calloc(size / 4, 4);
    assert(file != NULL && size % 4 == 0);
    cart_image_header header = {.magic = CART_MAGIC, .abi = cart_vector[0], .image_size = image_size};
    memcpy(file, &header, sizeof(header));
    for (uint32_t i = sizeof(header) / 4; i < image_size / 4; i++) file[i] = i * 2654435761u;
    file[image_size / 4] = RELOC_MAGIC;
    CartListing listing = {.name = "a cart", .section_offset = {sizeof(header)}, .section_packed_len = {4},
                           .section_len = {8}};
    memcpy((uint8_t*)file + size - sizeof(listing), &listing, sizeof(listing));
    return (uint8_t*)file;
}

static CartInstallResult add(const char* id, const char* game, uint32_t size) {
    uint8_t* file = cart_file(size);
    CartInstallResult result = cart_store_add(id, game, file, size);
    free(file);
    return result;
}

// where the cart with this id is stored, or 0
static uint32_t offset_of(const char* id) {
    uint32_t count, found = 0;
    uint32_t* offsets = cart_store_offsets(&count);
    for (uint32_t i = 0; i < count; i++) {
        cart_preamble preamble;
        cart_store_preamble(offsets[i], &preamble);
        if (strcmp(preamble.id, id) == 0) {
            assert(found == 0);
            found = offsets[i];
        }
    }
    free(offsets);
    return found;
}

static uint32_t cart_count(void) {
    uint32_t count;
    free(cart_store_offsets(&count));
    return count;
}

static cart_slots_header header_of(uint8_t sector) {
    cart_slots_header header;
    memcpy(&header, flash + sector * CART_IMAGE_ALIGN, sizeof(header));
    return header;
}

static cart_slot* slot_at(uint8_t sector, uint32_t slot) {
    return (cart_slot*)(flash + sector * CART_IMAGE_ALIGN + sizeof(cart_slots_header) + slot * sizeof(cart_slot));
}

// the current slot sector and how many of its slots were written
static uint8_t current_sector(uint32_t* written) {
    uint8_t sector = header_of(1).magic == CART_SLOTS_MAGIC && header_of(1).seq > header_of(0).seq ? 1 : 0;
    *written = 0;
    for (uint32_t i = 0; i < CART_SLOTS_PER_SECTOR; i++) {
        if (slot_at(sector, i)->sector != 0xffff || slot_at(sector, i)->state != CART_SLOT_ERASED) *written = i + 1;
    }
    return sector;
}

static void a_new_console(void) {
    memset(flash, 0xff, sizeof(flash));
    assert(cart_store_open());
    assert(cart_count() == 0);
    assert(header_of(0).magic == CART_SLOTS_MAGIC && header_of(0).seq == 1);
}

// a store in a format before the current one is no store: the console starts with no carts
static void another_format_is_no_store(void) {
    memset(flash, 0xff, sizeof(flash));
    const uint32_t old_directory[] = {0x34524944, 7, 0, 0};
    memcpy(flash, old_directory, sizeof(old_directory));
    assert(cart_store_open());
    assert(cart_count() == 0);
}

static void games_go_in_and_out_whole(void) {
    a_new_console();
    assert(add("lab_2_p8", "lab_p8", taking(3)) == INSTALL_OK);
    assert(add("lab_3_p8", "lab_p8", taking(2)) == INSTALL_OK);
    assert(add("lab_p8", "lab_p8", taking(2)) == INSTALL_OK);
    assert(add("solo_p8", "solo_p8", taking(1)) == INSTALL_OK);
    // a game id as long as an id can be, and one longer
    assert(add("x_p8", "a_game_with_thirty_one_chars_p8", taking(1)) == INSTALL_OK);
    assert(add("y_p8", "a_game_with_thirty_two_chars__p8", taking(1)) == INSTALL_NOT_A_CART);
    for (uint8_t opened = 0; opened < 2; opened++) {
        uint32_t count;
        CartStoreEntry* listed = cart_store_list(&count);
        assert(count == 5);
        for (uint32_t i = 0; i < count; i++) {
            const char* game = strncmp(listed[i].id, "lab", 3) == 0 ? "lab_p8" : strcmp(listed[i].id, "x_p8") == 0 ? "a_game_with_thirty_one_chars_p8" : "solo_p8";
            assert(strcmp(listed[i].game, game) == 0);
        }
        free(listed);
        // and the same once the console starts again
        assert(cart_store_open());
    }
    assert(cart_store_take_changed());

    // removing clears slots and erases nothing
    uint32_t erases = slot_sector_erases;
    assert(cart_store_remove_game("lab_p8") == REMOVE_OK);
    assert(slot_sector_erases == erases);
    assert(cart_count() == 2 && offset_of("solo_p8") != 0 && offset_of("x_p8") != 0);
    assert(cart_store_open() && cart_count() == 2 && offset_of("lab_2_p8") == 0);
    assert(cart_store_remove_game("lab_p8") == REMOVE_NOT_FOUND);
    // a part's id is not its game's
    assert(cart_store_remove_game("x_p8") == REMOVE_NOT_FOUND);
}

static bool fits(const CartPlacement* carts, uint32_t count) {
    return cart_store_fits(carts, count);
}

static void games_fit_where_their_carts_go(void) {
    a_new_console();
    // filled, then two gaps of 8 sectors opened apart: [0x2000, 0xa000) and [0x10000, 0x18000)
    assert(add("f1", "f1", taking(8)) == INSTALL_OK);
    assert(add("f2", "f2", taking(6)) == INSTALL_OK);
    assert(add("f3", "f3", taking(8)) == INSTALL_OK);
    assert(add("f4", "f4", taking((PARTITION_SIZE - 0x18000) / CART_IMAGE_ALIGN)) == INSTALL_OK);
    assert(!fits(&(CartPlacement){"more", taking(1), 0x100}, 1));
    assert(cart_store_remove_game("f1") == REMOVE_OK && cart_store_remove_game("f3") == REMOVE_OK);

    assert(fits((CartPlacement[]){{"a", taking(8), 0x7000}}, 1));
    assert(!fits((CartPlacement[]){{"a", taking(9), 0x7000}}, 1));
    // one cart in each gap
    assert(fits((CartPlacement[]){{"a", taking(6), 0x5000}, {"b", taking(6), 0x5000}}, 2));
    // 15 of the 16 sectors free, but what's left of either gap after the first two is 2
    assert(!fits((CartPlacement[]){{"a", taking(6), 0x5000}, {"b", taking(6), 0x5000}, {"c", taking(3), 0x2000}}, 3));
    // a cart replacing f2 frees f2's place once it's in, which joins the second gap
    assert(fits((CartPlacement[]){{"f2", taking(8), 0x7000}, {"b", taking(14), 0xd000}}, 2));
    assert(!fits((CartPlacement[]){{"new", taking(8), 0x7000}, {"b", taking(14), 0xd000}}, 2));
    // and the store places them where it said
    assert(add("f2", "g", taking(8)) == INSTALL_OK && add("b", "g", taking(14)) == INSTALL_OK);
    assert(offset_of("f2") == FILES_START && offset_of("b") == 0xa000);
}

// installing again and again uses the slots up, and only then are the live ones copied into the other sector
static void slots_are_compacted_once_used_up(void) {
    a_new_console();
    assert(add("kept", "kept", taking(1)) == INSTALL_OK);
    uint32_t erases = slot_sector_erases;
    for (uint32_t i = 0; i < CART_SLOTS_PER_SECTOR; i++) assert(add("again", "again", taking(1)) == INSTALL_OK);
    // the first sector's slots, all written, were copied into the second's once more were needed
    assert(slot_sector_erases == erases + 1);
    uint32_t written;
    assert(current_sector(&written) == 1 && header_of(1).seq == 2 && written == 3);
    assert(cart_store_open() && cart_count() == 2 && offset_of("kept") != 0 && offset_of("again") != 0);

    // a store whose every slot is a live cart's has no room for one more, though it has the space
    partition.size = LARGE_PARTITION_SIZE;
    a_new_console();
    for (uint32_t i = 0; i < CART_SLOTS_PER_SECTOR; i++) {
        char id[CART_ID_LEN];
        snprintf(id, sizeof(id), "c%u", i);
        assert(add(id, id, taking(1)) == INSTALL_OK);
    }
    assert(!fits(&(CartPlacement){"more", taking(1), 0x100}, 1));
    assert(add("more", "more", taking(1)) == INSTALL_DIRECTORY_FULL);
    assert(cart_store_remove_game("c0") == REMOVE_OK);
    assert(fits(&(CartPlacement){"more", taking(1), 0x100}, 1) && add("more", "more", taking(1)) == INSTALL_OK);
    assert(cart_store_open() && cart_count() == CART_SLOTS_PER_SECTOR);
    partition.size = PARTITION_SIZE;
}

// a slot whose place was written and not its state, as power lost between the two leaves it, is no cart, and the
// next install takes the slot after it
static void a_slot_not_committed_is_no_cart(void) {
    a_new_console();
    assert(add("a", "a", taking(1)) == INSTALL_OK);
    uint32_t written;
    uint8_t sector = current_sector(&written);
    assert(written == 1);
    slot_at(sector, 1)->sector = offset_of("a") / CART_IMAGE_ALIGN;
    assert(cart_store_open() && cart_count() == 1);
    assert(add("b", "b", taking(1)) == INSTALL_OK);
    assert(slot_at(sector, 2)->state == CART_SLOT_LIVE && offset_of("b") == slot_at(sector, 2)->sector * CART_IMAGE_ALIGN);
    assert(cart_store_open() && cart_count() == 2);
}

// power lost after an install committed its slot and before it cleared the old one leaves both committed: the
// later is the cart, and the earlier is cleared
static void installed_twice_keeps_the_later(void) {
    a_new_console();
    assert(add("a", "a", taking(1)) == INSTALL_OK);
    assert(add("b", "b", taking(1)) == INSTALL_OK);
    uint32_t b_at = offset_of("b");
    // b's preamble says it's a, as a second install of a would have written it
    memcpy(flash + b_at + offsetof(cart_preamble, id), "a\0", 2);
    assert(cart_store_open() && cart_count() == 1 && offset_of("a") == b_at);
    uint32_t written;
    uint8_t sector = current_sector(&written);
    assert(slot_at(sector, 0)->state == CART_SLOT_CLEARED && slot_at(sector, 1)->state == CART_SLOT_LIVE);
}

// the listing is what the menu shows without looking at the cart, so a cart whose listing isn't whole is refused
static void a_listing_not_whole_is_refused(void) {
    a_new_console();
    uint32_t size = taking(1);
    uint8_t* file = cart_file(size);
    CartListing* listing = (CartListing*)(file + size - sizeof(CartListing));
    memset(listing->name, 'x', sizeof(listing->name));
    assert(cart_store_add("a", "a", file, size) == INSTALL_NOT_A_CART);
    free(file);
    file = cart_file(size);
    listing = (CartListing*)(file + size - sizeof(CartListing));
    listing->section_offset[CART_LABEL] = size;
    listing->section_packed_len[CART_LABEL] = 1;
    assert(cart_store_add("a", "a", file, size) == INSTALL_NOT_A_CART);
    free(file);
    // and the listing a store keeps has its section offsets from the preamble's start
    assert(add("a", "a", size) == INSTALL_OK);
    cart_preamble preamble;
    cart_store_preamble(offset_of("a"), &preamble);
    assert(strcmp(preamble.listing.name, "a cart") == 0 && preamble.size == size &&
           preamble.listing.section_offset[CART_GFX] == CART_PREAMBLE_SIZE + sizeof(cart_image_header));
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    a_new_console();
    another_format_is_no_store();
    games_go_in_and_out_whole();
    games_fit_where_their_carts_go();
    slots_are_compacted_once_used_up();
    a_slot_not_committed_is_no_cart();
    installed_twice_keeps_the_later();
    a_listing_not_whole_is_refused();
    printf("ok\n");
    return 0;
}
