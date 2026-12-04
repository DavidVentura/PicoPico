#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cart_store.h"

#define MAX(a, b) ((a) > (b) ? (a) : (b))

// The ESP's cart store (esp/cart_store.c) over a carts partition in memory: a console's DIR3 directory becoming a
// DIR4 one without losing a cart, games going in and out whole, and whether a game fits judged by where its carts
// would go rather than by how much room there is in all.

#define PARTITION_SIZE 0x40000
#define FILES_START (CART_DIR_SIZE * CART_DIR_COPIES)
#define RELOC_MAGIC 0x324C4552

const uint32_t cart_vector[] = {0x5eed1234};

static uint8_t flash[PARTITION_SIZE];
static const esp_partition_t partition = {.address = 0x150000, .size = PARTITION_SIZE};
// a write the test makes fail, as flash wearing out would
static bool writes_fail;

const esp_partition_t* esp_partition_find_first(esp_partition_type_t type, int subtype, const char* label) {
    assert(type == ESP_PARTITION_TYPE_DATA && strcmp(label, "carts") == 0);
    return &partition;
}

esp_err_t esp_partition_read(const esp_partition_t* p, size_t offset, void* dst, size_t size) {
    assert(p == &partition && offset + size <= PARTITION_SIZE);
    memcpy(dst, flash + offset, size);
    return ESP_OK;
}

// as flash does it: a write only clears bits, so writing where nothing was erased shows
esp_err_t esp_partition_write(const esp_partition_t* p, size_t offset, const void* src, size_t size) {
    assert(p == &partition && offset + size <= PARTITION_SIZE);
    if (writes_fail) return ESP_FAIL;
    for (size_t i = 0; i < size; i++) flash[offset + i] &= ((const uint8_t*)src)[i];
    return ESP_OK;
}

esp_err_t esp_partition_erase_range(const esp_partition_t* p, size_t offset, size_t size) {
    assert(p == &partition && offset % 0x1000 == 0 && size % 0x1000 == 0 && offset + size <= PARTITION_SIZE);
    if (writes_fail) return ESP_FAIL;
    memset(flash + offset, 0xff, size);
    return ESP_OK;
}

// a cart file of this size that the store takes: a header, an image and no fixups
static uint8_t* cart_file(uint32_t size) {
    uint32_t image_size = size - 12;
    uint32_t* file = calloc(size / 4, 4);
    assert(file != NULL && size % 4 == 0);
    cart_image_header header = {.magic = CART_MAGIC, .abi = cart_vector[0], .image_size = image_size};
    memcpy(file, &header, sizeof(header));
    for (uint32_t i = sizeof(header) / 4; i < image_size / 4; i++) file[i] = i * 2654435761u;
    file[image_size / 4] = RELOC_MAGIC;
    return (uint8_t*)file;
}

static CartInstallResult add(const char* id, const char* game, uint32_t size) {
    uint8_t* file = cart_file(size);
    CartInstallResult result = cart_store_add(id, game, file, size);
    free(file);
    return result;
}

static const cart_dir_entry* find(const cart_dir_entry* entries, uint32_t count, const char* id) {
    for (uint32_t i = 0; i < count; i++) {
        if (strcmp(entries[i].id, id) == 0) return &entries[i];
    }
    return NULL;
}

static cart_dir_header header_of(uint8_t copy) {
    cart_dir_header header;
    memcpy(&header, flash + copy * CART_DIR_SIZE, sizeof(header));
    return header;
}

static void a_new_console(void) {
    memset(flash, 0xff, sizeof(flash));
    assert(cart_store_open());
    uint32_t count;
    free(cart_store_entries(&count));
    assert(count == 0);
}

static void dir3_becomes_dir4(void) {
    memset(flash, 0xff, sizeof(flash));
    cart_dir3_entry old[2] = {
        {.id = "celeste_p8", .offset = FILES_START, .size = 0x2a10, .source_crc = 0x11111111},
        {.id = "terranova_p8", .offset = FILES_START + 0x3000, .size = 0x1ff0, .source_crc = 0x22222222},
    };
    cart_dir_header header = {CART_DIR3_MAGIC, 7, 2, cart_store_crc32((const uint8_t*)old, sizeof(old))};
    memcpy(flash, &header, sizeof(header));
    memcpy(flash + sizeof(header), old, sizeof(old));

    assert(cart_store_open());
    uint32_t count;
    cart_dir_entry* entries = cart_store_entries(&count);
    assert(count == 2);
    for (uint8_t i = 0; i < 2; i++) {
        const cart_dir_entry* entry = find(entries, count, old[i].id);
        assert(entry != NULL && strcmp(entry->game, old[i].id) == 0);
        assert(entry->offset == old[i].offset && entry->size == old[i].size && entry->source_crc == old[i].source_crc);
    }
    free(entries);
    // written to the other copy, the next in sequence; the DIR3 one is as it was
    assert(header_of(1).magic == CART_DIR_MAGIC && header_of(1).seq == 8 && header_of(1).count == 2);
    assert(header_of(0).magic == CART_DIR3_MAGIC && header_of(0).seq == 7);

    // the next start reads the DIR4 copy and writes nothing
    uint8_t before[FILES_START];
    memcpy(before, flash, sizeof(before));
    assert(cart_store_open());
    entries = cart_store_entries(&count);
    assert(count == 2 && find(entries, count, "terranova_p8") != NULL);
    free(entries);
    assert(memcmp(before, flash, sizeof(before)) == 0);

    // a conversion that can't be written still lists the carts, and the next start converts again
    memcpy(flash + CART_DIR_SIZE, &(cart_dir_header){0}, sizeof(cart_dir_header));
    writes_fail = true;
    assert(cart_store_open());
    writes_fail = false;
    CartStoreEntry* listed = cart_store_list(&count);
    assert(count == 2 && strcmp(listed[0].game, listed[0].id) == 0);
    free(listed);
    assert(cart_store_open());
    assert(header_of(1).magic == CART_DIR_MAGIC && header_of(1).count == 2);
}

static void games_go_in_and_out_whole(void) {
    a_new_console();
    assert(add("lab_2_p8", "lab_p8", 0x3000) == INSTALL_OK);
    assert(add("lab_3_p8", "lab_p8", 0x2000) == INSTALL_OK);
    assert(add("lab_p8", "lab_p8", 0x2000) == INSTALL_OK);
    assert(add("solo_p8", "solo_p8", 0x1000) == INSTALL_OK);
    // a game id as long as an id can be, and one longer
    assert(add("x_p8", "a_game_with_thirty_one_chars_p8", 0x1000) == INSTALL_OK);
    assert(add("y_p8", "a_game_with_thirty_two_chars__p8", 0x1000) == INSTALL_NOT_A_CART);
    uint32_t count;
    CartStoreEntry* listed = cart_store_list(&count);
    assert(count == 5);
    for (uint32_t i = 0; i < count; i++) {
        const char* game = strncmp(listed[i].id, "lab", 3) == 0 ? "lab_p8" : strcmp(listed[i].id, "x_p8") == 0 ? "a_game_with_thirty_one_chars_p8" : "solo_p8";
        assert(strcmp(listed[i].game, game) == 0);
    }
    free(listed);
    assert(cart_store_take_changed());

    uint32_t seq = MAX(header_of(0).seq, header_of(1).seq);
    assert(cart_store_remove_game("lab_p8") == REMOVE_OK);
    // the game's three carts in one directory write
    assert(MAX(header_of(0).seq, header_of(1).seq) == seq + 1);
    cart_dir_entry* entries = cart_store_entries(&count);
    assert(count == 2 && find(entries, count, "solo_p8") != NULL && find(entries, count, "x_p8") != NULL);
    free(entries);
    assert(cart_store_remove_game("lab_p8") == REMOVE_NOT_FOUND);
    // a part's id is not its game's
    assert(cart_store_remove_game("x_p8") == REMOVE_NOT_FOUND);
}

static bool fits(const CartPlacement* carts, uint32_t count) {
    return cart_store_fits(carts, count);
}

static void games_fit_where_their_carts_go(void) {
    a_new_console();
    // filled, then two gaps of 0x8000 opened apart: [0x2000, 0xa000) and [0x10000, 0x18000)
    assert(add("f1", "f1", 0x8000) == INSTALL_OK);
    assert(add("f2", "f2", 0x6000) == INSTALL_OK);
    assert(add("f3", "f3", 0x8000) == INSTALL_OK);
    assert(add("f4", "f4", PARTITION_SIZE - 0x18000) == INSTALL_OK);
    assert(!fits(&(CartPlacement){"more", 0x1000, 0x1000 - 12}, 1));
    assert(cart_store_remove_game("f1") == REMOVE_OK && cart_store_remove_game("f3") == REMOVE_OK);

    assert(fits((CartPlacement[]){{"a", 0x8000, 0x7000}}, 1));
    assert(!fits((CartPlacement[]){{"a", 0x9000, 0x7000}}, 1));
    // one cart in each gap
    assert(fits((CartPlacement[]){{"a", 0x6000, 0x5000}, {"b", 0x6000, 0x5000}}, 2));
    // 0xf000 of the 0x10000 free, but what's left of either gap after the first two is 0x2000
    assert(!fits((CartPlacement[]){{"a", 0x6000, 0x5000}, {"b", 0x6000, 0x5000}, {"c", 0x3000, 0x2000}}, 3));
    // a cart replacing f2 frees f2's place once it's in, which joins the second gap
    assert(fits((CartPlacement[]){{"f2", 0x8000, 0x7000}, {"b", 0xe000, 0xd000}}, 2));
    assert(!fits((CartPlacement[]){{"new", 0x8000, 0x7000}, {"b", 0xe000, 0xd000}}, 2));
    // and the store places them where it said
    assert(add("f2", "g", 0x8000) == INSTALL_OK && add("b", "g", 0xe000) == INSTALL_OK);
    uint32_t count;
    cart_dir_entry* entries = cart_store_entries(&count);
    assert(find(entries, count, "f2")->offset == FILES_START && find(entries, count, "b")->offset == 0xa000);
    free(entries);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    a_new_console();
    dir3_becomes_dir4();
    games_go_in_and_out_whole();
    games_fit_where_their_carts_go();
    printf("ok\n");
    return 0;
}
