#include <assert.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "cart_store.h"

static const char* TAG = "cart_store";

// the first word of the vector is its ABI hash (scripts/cart_vector.py)
extern const uint32_t cart_vector[];

#define FILES_START (CART_IMAGE_ALIGN * CART_SLOT_SECTORS)
// what cart_file.py writes after the image
#define RELOC_MAGIC 0x324C4552
_Static_assert(CART_SLOT_SECTORS == 2, "compacting copies the slots into the sector not in use");

// An installed cart: where its preamble starts, how far it reaches with its file, and its slot. Its id and game
// are in its preamble, read when asked for, so the store's memory doesn't grow with long ids.
typedef struct {
    uint32_t offset;
    uint32_t size;
    uint16_t slot;
} Placed;

static const esp_partition_t* partition;
// the carts, which installing and removing change; guarded by store_lock, as the console's task changes them while
// the game's reads them
static SemaphoreHandle_t store_lock;
static Placed placed[CART_SLOTS_PER_SECTOR];
static uint32_t placed_count;
static uint8_t slots_sector;
static uint32_t slots_seq;
// the first slot of the current sector never written; the slots past it are erased
static uint32_t next_slot;
static volatile bool changed;

// zlib's CRC-32, as the catalogue and scripts/esp_console.py compute it
static uint32_t crc32(uint32_t crc, const uint8_t* data, size_t len) {
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1));
    }
    return ~crc;
}

static uint32_t align_up(uint32_t value, uint32_t to) {
    return (value + to - 1) & ~(to - 1);
}

static uint32_t slot_address(uint8_t sector, uint32_t slot) {
    return sector * CART_IMAGE_ALIGN + sizeof(cart_slots_header) + slot * sizeof(cart_slot);
}

static void read_preamble(uint32_t offset, cart_preamble* out) {
    ESP_ERROR_CHECK(esp_partition_read(partition, offset, out, sizeof(*out)));
}

static bool same_id(const char* a, const char* b) {
    return strncmp(a, b, CART_ID_LEN) == 0;
}

// The current slot sector, the one with the higher sequence number of those whose header was written; -1 if
// neither was.
static int8_t current_sector(cart_slots_header* header) {
    int8_t current = -1;
    for (uint8_t sector = 0; sector < CART_SLOT_SECTORS; sector++) {
        cart_slots_header read;
        ESP_ERROR_CHECK(esp_partition_read(partition, sector * CART_IMAGE_ALIGN, &read, sizeof(read)));
        if (read.magic != CART_SLOTS_MAGIC || (current >= 0 && read.seq <= header->seq)) continue;
        *header = read;
        current = sector;
    }
    return current;
}

// Makes the sector the current one with this sequence number, holding the carts in placed in its first slots,
// which they're moved to; the header goes last, so until it's in the other sector stays current.
static bool start_sector(uint8_t sector, uint32_t seq) {
    cart_slot* slots = malloc((placed_count + 1) * sizeof(cart_slot));
    assert(slots != NULL);
    for (uint32_t i = 0; i < placed_count; i++) {
        slots[i] = (cart_slot){.sector = placed[i].offset / CART_IMAGE_ALIGN, .state = CART_SLOT_LIVE};
    }
    cart_slots_header header = {.magic = CART_SLOTS_MAGIC, .seq = seq};
    bool written = esp_partition_erase_range(partition, sector * CART_IMAGE_ALIGN, CART_IMAGE_ALIGN) == ESP_OK &&
                   esp_partition_write(partition, slot_address(sector, 0), slots, placed_count * sizeof(cart_slot)) == ESP_OK &&
                   esp_partition_write(partition, sector * CART_IMAGE_ALIGN, &header, sizeof(header)) == ESP_OK;
    free(slots);
    if (!written) return false;
    for (uint32_t i = 0; i < placed_count; i++) placed[i].slot = i;
    slots_sector = sector;
    slots_seq = seq;
    next_slot = placed_count;
    return true;
}

static bool clear_slot(uint16_t slot) {
    uint16_t cleared = CART_SLOT_CLEARED;
    return esp_partition_write(partition, slot_address(slots_sector, slot) + offsetof(cart_slot, state), &cleared,
                               sizeof(cleared)) == ESP_OK;
}

// The carts the current sector's committed slots say, a later slot for an id replacing an earlier one: an
// install that lost power after committing its slot and before clearing the old one leaves both. The earlier is
// cleared then.
static void read_slots(void) {
    cart_slot* slots = malloc(CART_SLOTS_PER_SECTOR * sizeof(cart_slot));
    char (*ids)[CART_ID_LEN] = malloc(CART_SLOTS_PER_SECTOR * CART_ID_LEN);
    assert(slots != NULL && ids != NULL);
    ESP_ERROR_CHECK(esp_partition_read(partition, slot_address(slots_sector, 0), slots,
                                       CART_SLOTS_PER_SECTOR * sizeof(cart_slot)));
    next_slot = CART_SLOTS_PER_SECTOR;
    while (next_slot > 0 && slots[next_slot - 1].sector == 0xffff && slots[next_slot - 1].state == CART_SLOT_ERASED) {
        next_slot--;
    }
    placed_count = 0;
    for (uint32_t slot = 0; slot < next_slot; slot++) {
        if (slots[slot].state != CART_SLOT_LIVE) continue;
        uint32_t offset = slots[slot].sector * CART_IMAGE_ALIGN;
        cart_preamble preamble;
        // committed only once its cart and preamble were written and read back, so this is damaged flash
        assert(offset >= FILES_START && offset + sizeof(preamble) <= partition->size);
        read_preamble(offset, &preamble);
        assert(preamble.magic == CART_PREAMBLE_MAGIC);
        Placed cart = {.offset = offset, .size = CART_PREAMBLE_SIZE + preamble.size, .slot = slot};
        uint32_t at = placed_count;
        for (uint32_t i = 0; i < placed_count; i++) {
            if (same_id(ids[i], preamble.id)) at = i;
        }
        if (at < placed_count) {
            ESP_LOGW(TAG, "%.*s was installed twice; keeping the later", CART_ID_LEN, preamble.id);
            bool cleared = clear_slot(placed[at].slot);
            assert(cleared);
        } else {
            placed_count++;
        }
        placed[at] = cart;
        memcpy(ids[at], preamble.id, CART_ID_LEN);
    }
    free(ids);
    free(slots);
}

bool cart_store_open(void) {
    partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "carts");
    if (partition == NULL) {
        ESP_LOGE(TAG, "no carts partition");
        return false;
    }
    // so an offset in the partition is the same offset in a flash page
    assert(partition->address % CART_PAGE_SIZE == 0);
    // so no cart's sector reads as an erased slot's
    assert(partition->size / CART_IMAGE_ALIGN < 0xffff);
    if (store_lock == NULL) store_lock = xSemaphoreCreateMutex();
    assert(store_lock != NULL);
    cart_slots_header header;
    int8_t current = current_sector(&header);
    if (current >= 0) {
        slots_sector = current;
        slots_seq = header.seq;
        read_slots();
        return true;
    }
    // a new console, or one whose store is in another format: no carts yet
    ESP_LOGW(TAG, "the carts partition holds no slots; starting with no carts");
    placed_count = 0;
    return start_sector(0, 1);
}

const esp_partition_t* cart_store_partition(void) {
    return partition;
}

uint32_t* cart_store_offsets(uint32_t* count) {
    xSemaphoreTake(store_lock, portMAX_DELAY);
    uint32_t* offsets = malloc((placed_count + 1) * sizeof(uint32_t));
    assert(offsets != NULL);
    for (uint32_t i = 0; i < placed_count; i++) offsets[i] = placed[i].offset;
    *count = placed_count;
    xSemaphoreGive(store_lock);
    return offsets;
}

void cart_store_preamble(uint32_t offset, cart_preamble* out) {
    read_preamble(offset, out);
}

CartStoreEntry* cart_store_list(uint32_t* count) {
    uint32_t* offsets = cart_store_offsets(count);
    CartStoreEntry* list = malloc((*count + 1) * sizeof(CartStoreEntry));
    assert(list != NULL);
    for (uint32_t i = 0; i < *count; i++) {
        cart_preamble preamble;
        read_preamble(offsets[i], &preamble);
        list[i] = (CartStoreEntry){.size = preamble.size, .source_crc = preamble.source_crc};
        memcpy(list[i].id, preamble.id, CART_ID_LEN);
        memcpy(list[i].game, preamble.game, CART_ID_LEN);
    }
    free(offsets);
    return list;
}

uint32_t cart_store_capacity(void) {
    return partition->size;
}

uint32_t cart_store_abi(void) {
    return cart_vector[0];
}

CartInstallResult cart_store_add(const char* id, const char* game, uint8_t* file, uint32_t size) {
    uint32_t offset;
    return cart_store_install(id, game, file, size, &offset);
}

uint32_t cart_store_crc32(const uint8_t* data, size_t len) {
    return crc32(0, data, len);
}

bool cart_store_take_changed(void) {
    bool was = changed;
    changed = false;
    return was;
}

static int compare_offsets(const void* a, const void* b) {
    uint32_t x = ((const Placed*)a)->offset, y = ((const Placed*)b)->offset;
    return x < y ? -1 : x > y;
}

// The first gap among these carts a cart of this size (its preamble and file) fits in, where its image, after the
// preamble, also fits its windows from where it lands in its page. Every cart owns whole sectors, so erasing one's
// never touches another.
static bool find_gap(const Placed* carts, uint32_t count, uint32_t size, uint32_t image_size, uint32_t* found) {
    Placed* sorted = malloc((count + 1) * sizeof(Placed));
    assert(sorted != NULL);
    memcpy(sorted, carts, count * sizeof(Placed));
    qsort(sorted, count, sizeof(Placed), compare_offsets);
    uint32_t cursor = FILES_START;
    bool ok = false;
    for (uint32_t i = 0; i <= count && !ok; i++) {
        uint32_t gap_end = i < count ? sorted[i].offset : partition->size;
        for (uint32_t at = cursor; at + size <= gap_end; at += CART_IMAGE_ALIGN) {
            if ((at + CART_PREAMBLE_SIZE) % CART_PAGE_SIZE + image_size <= CART_IMAGE_MAX) {
                *found = at;
                ok = true;
                break;
            }
        }
        if (i < count) cursor = align_up(sorted[i].offset + sorted[i].size, CART_IMAGE_ALIGN);
    }
    free(sorted);
    return ok;
}

// the carts' index in placed with this id, or placed_count
static uint32_t placed_with_id(const Placed* carts, uint32_t count, const char* id) {
    for (uint32_t i = 0; i < count; i++) {
        cart_preamble preamble;
        read_preamble(carts[i].offset, &preamble);
        if (same_id(preamble.id, id)) return i;
    }
    return count;
}

// The file's fixups (scripts/cart_file.py): the image offsets of its address words and of its call8s into the
// vector, increasing, each as a ULEB128 gap from the one before (in words for the words, bytes for the calls).
typedef struct {
    const uint8_t* stream;
    const uint8_t* end;
    uint32_t word_count;
    uint32_t call_count;
} Fixups;

// the next offset, false past the end of the stream or for a gap that doesn't fit 32 bits
static bool next_offset(const uint8_t** at, const uint8_t* end, uint32_t unit, uint32_t* offset) {
    uint32_t value = 0;
    for (uint8_t shift = 0; shift < 32; shift += 7) {
        if (*at >= end) return false;
        uint8_t byte = *(*at)++;
        value |= (uint32_t)(byte & 0x7f) << shift;
        if (!(byte & 0x80)) {
            *offset += value * unit;
            return true;
        }
    }
    return false;
}

// whether the fixups, which end where the listing starts, are well formed and stay inside the image, every one of
// them
static bool read_fixups(const uint8_t* file, uint32_t size, uint32_t image_size, Fixups* out) {
    uint32_t at = align_up(image_size, 4);
    if (at + 12 > size) return false;
    const uint32_t* words = (const uint32_t*)(file + at);
    if (words[0] != RELOC_MAGIC) return false;
    *out = (Fixups){.stream = file + at + 12, .end = file + size, .word_count = words[1], .call_count = words[2]};
    const uint8_t* p = out->stream;
    uint32_t offset = 0;
    for (uint32_t i = 0; i < out->word_count; i++) {
        if (!next_offset(&p, out->end, 4, &offset) || offset + 4 > image_size) return false;
    }
    offset = 0;
    for (uint32_t i = 0; i < out->call_count; i++) {
        if (!next_offset(&p, out->end, 1, &offset) || offset + 3 > image_size) return false;
    }
    return p == out->end;
}

// What scripts/cart_file.py's relocations are for: the cart's own addresses move with it, its calls into the
// vector, which stays put, reach back that much further.
static bool apply_fixups(uint8_t* file, const Fixups* fixups, uint32_t in_page) {
    const uint8_t* p = fixups->stream;
    uint32_t offset = 0;
    for (uint32_t i = 0; i < fixups->word_count; i++) {
        next_offset(&p, fixups->end, 4, &offset);
        *(uint32_t*)(file + offset) += in_page;
    }
    offset = 0;
    for (uint32_t i = 0; i < fixups->call_count; i++) {
        next_offset(&p, fixups->end, 1, &offset);
        uint8_t* insn_at = file + offset;
        uint32_t insn = insn_at[0] | insn_at[1] << 8 | insn_at[2] << 16;
        // CALL8: op0 5, n 2, then an 18-bit signed displacement in words
        if ((insn & 0x3f) != 0x25) return false;
        int32_t displacement = (int32_t)(insn << 8) >> 14;
        displacement -= in_page / 4;
        if (displacement < -0x20000 || displacement >= 0x20000) return false;
        insn = (insn & 0x3f) | ((uint32_t)displacement & 0x3ffff) << 6;
        insn_at[0] = insn;
        insn_at[1] = insn >> 8;
        insn_at[2] = insn >> 16;
    }
    ((cart_image_header*)file)->link_offset = in_page;
    return true;
}

static bool written_as(uint32_t offset, const uint8_t* file, uint32_t size) {
    uint8_t chunk[256];
    for (uint32_t at = 0; at < size; at += sizeof(chunk)) {
        uint32_t n = size - at < sizeof(chunk) ? size - at : sizeof(chunk);
        if (esp_partition_read(partition, offset + at, chunk, n) != ESP_OK) return false;
        if (memcmp(chunk, file + at, n) != 0) return false;
    }
    return true;
}

// Places the carts as installing them one after another would, each in the first gap left by the ones before it
// and replacing its own id's only once it's in: carts go where gaps are, so their sizes adding up isn't enough.
bool cart_store_fits(const CartPlacement* carts, uint32_t count) {
    xSemaphoreTake(store_lock, portMAX_DELAY);
    Placed* trial = malloc((placed_count + count + 1) * sizeof(Placed));
    char (*ids)[CART_ID_LEN] = malloc((placed_count + count + 1) * CART_ID_LEN);
    assert(trial != NULL && ids != NULL);
    memcpy(trial, placed, placed_count * sizeof(Placed));
    for (uint32_t i = 0; i < placed_count; i++) {
        cart_preamble preamble;
        read_preamble(placed[i].offset, &preamble);
        memcpy(ids[i], preamble.id, CART_ID_LEN);
    }
    uint32_t trial_count = placed_count;
    bool fits = true;
    for (uint32_t c = 0; c < count && fits; c++) {
        uint32_t offset = 0;
        fits = find_gap(trial, trial_count, CART_PREAMBLE_SIZE + carts[c].size, carts[c].image_size, &offset);
        uint32_t at = trial_count;
        for (uint32_t i = 0; i < trial_count; i++) {
            if (same_id(ids[i], carts[c].id)) at = i;
        }
        // a slot for it, which compacting leaves unless every one is a live cart's, the one it replaces included
        fits &= trial_count < CART_SLOTS_PER_SECTOR;
        trial[at] = (Placed){.offset = offset, .size = CART_PREAMBLE_SIZE + carts[c].size};
        strncpy(ids[at], carts[c].id, CART_ID_LEN);
        if (at == trial_count) trial_count++;
    }
    free(ids);
    free(trial);
    xSemaphoreGive(store_lock);
    return fits;
}

// whether the file's listing (cart_file.py) is whole: its strings ended and its sections in the image
static bool listing_fits(const CartListing* listing, uint32_t image_size) {
    if (memchr(listing->name, 0, sizeof(listing->name)) == NULL ||
        memchr(listing->author, 0, sizeof(listing->author)) == NULL ||
        memchr(listing->version, 0, sizeof(listing->version)) == NULL ||
        memchr(listing->filename, 0, sizeof(listing->filename)) == NULL) {
        return false;
    }
    for (uint8_t k = 0; k < CART_SECTION_COUNT; k++) {
        uint32_t at = listing->section_offset[k];
        // nothing unpacks to more than the sprite sheet
        if (at > image_size || listing->section_packed_len[k] > image_size - at || listing->section_len[k] > 0x2000) {
            return false;
        }
    }
    return true;
}

// Writes the cart with its preamble at offset, adjusted for where its image lands, and reads both back.
static bool write_cart(uint32_t offset, const cart_preamble* preamble, uint8_t* file, const Fixups* fixups) {
    if (!apply_fixups(file, fixups, (offset + CART_PREAMBLE_SIZE) % CART_PAGE_SIZE)) return false;
    uint32_t size = preamble->size;
    if (esp_partition_erase_range(partition, offset, align_up(CART_PREAMBLE_SIZE + size, CART_IMAGE_ALIGN)) != ESP_OK) {
        return false;
    }
    return esp_partition_write(partition, offset + CART_PREAMBLE_SIZE, file, size) == ESP_OK &&
           written_as(offset + CART_PREAMBLE_SIZE, file, size) &&
           esp_partition_write(partition, offset, preamble, sizeof(*preamble)) == ESP_OK &&
           written_as(offset, (const uint8_t*)preamble, sizeof(*preamble));
}

// Points the next slot at the cart and commits it: its place first, then its state, so power lost between the two
// leaves a slot that isn't committed.
static bool commit_slot(uint32_t offset) {
    uint32_t address = slot_address(slots_sector, next_slot);
    uint16_t sector = offset / CART_IMAGE_ALIGN, live = CART_SLOT_LIVE;
    next_slot++;
    return esp_partition_write(partition, address + offsetof(cart_slot, sector), &sector, sizeof(sector)) == ESP_OK &&
           esp_partition_write(partition, address + offsetof(cart_slot, state), &live, sizeof(live)) == ESP_OK;
}

CartInstallResult cart_store_install(const char* id, const char* game, uint8_t* file, uint32_t size, uint32_t* offset) {
    if (size < sizeof(cart_image_header) + sizeof(CartListing) || (uintptr_t)file % 4 != 0) return INSTALL_NOT_A_CART;
    const cart_image_header* header = (const cart_image_header*)file;
    if (header->magic != CART_MAGIC || header->link_offset != 0 || header->image_size > size - sizeof(CartListing)) {
        return INSTALL_NOT_A_CART;
    }
    if (header->abi != cart_vector[0]) return INSTALL_OUTDATED;
    uint32_t relocs_size = size - sizeof(CartListing);
    CartListing listing;
    memcpy(&listing, file + relocs_size, sizeof(listing));
    Fixups fixups;
    if (!read_fixups(file, relocs_size, header->image_size, &fixups) || !listing_fits(&listing, header->image_size)) {
        return INSTALL_NOT_A_CART;
    }
    if (strlen(id) >= CART_ID_LEN || strlen(game) >= CART_ID_LEN) return INSTALL_NOT_A_CART;
    cart_preamble preamble = {
        .magic = CART_PREAMBLE_MAGIC,
        .size = size,
        // before placing it changes the file
        .source_crc = crc32(0, file, size),
        .abi = header->abi,
        .listing = listing,
    };
    strncpy(preamble.id, id, CART_ID_LEN);
    strncpy(preamble.game, game, CART_ID_LEN);
    for (uint8_t k = 0; k < CART_SECTION_COUNT; k++) preamble.listing.section_offset[k] += CART_PREAMBLE_SIZE;

    xSemaphoreTake(store_lock, portMAX_DELAY);
    CartInstallResult result = INSTALL_OK;
    // the old cart of this id stays where it is until the new one's slot is committed, so the new one goes elsewhere
    uint32_t old = placed_with_id(placed, placed_count, id);
    // compacting leaves room unless every slot is a live cart's
    if (next_slot == CART_SLOTS_PER_SECTOR && !start_sector(1 - slots_sector, slots_seq + 1)) {
        result = INSTALL_WRITE_FAILED;
    } else if (next_slot == CART_SLOTS_PER_SECTOR) {
        result = INSTALL_DIRECTORY_FULL;
    } else if (!find_gap(placed, placed_count, CART_PREAMBLE_SIZE + size, header->image_size, offset)) {
        result = INSTALL_NO_SPACE;
    } else if (!write_cart(*offset, &preamble, file, &fixups) || !commit_slot(*offset)) {
        result = INSTALL_WRITE_FAILED;
    } else {
        Placed cart = {.offset = *offset, .size = CART_PREAMBLE_SIZE + size, .slot = next_slot - 1};
        // its slot cleared after the new one's is in; power lost between the two leaves both, and opening the
        // store keeps the later
        if (old < placed_count && !clear_slot(placed[old].slot)) result = INSTALL_WRITE_FAILED;
        placed[old] = cart;
        if (old == placed_count) placed_count++;
        changed = true;
    }
    xSemaphoreGive(store_lock);
    return result;
}

// Takes the game's carts out, its entry first: the menu lists a game by its entry, so power lost halfway leaves
// parts that nothing lists, which installing the game again replaces. The freed space is simply in no slot any
// more, and is erased when something is installed there.
CartRemoveResult cart_store_remove_game(const char* game) {
    xSemaphoreTake(store_lock, portMAX_DELAY);
    bool* of_game = calloc(placed_count + 1, sizeof(bool));
    assert(of_game != NULL);
    uint32_t entry = placed_count, found = 0;
    for (uint32_t i = 0; i < placed_count; i++) {
        cart_preamble preamble;
        read_preamble(placed[i].offset, &preamble);
        of_game[i] = same_id(preamble.game, game);
        found += of_game[i];
        if (of_game[i] && same_id(preamble.id, game)) entry = i;
    }
    CartRemoveResult result = found == 0 ? REMOVE_NOT_FOUND : REMOVE_OK;
    if (entry < placed_count && !clear_slot(placed[entry].slot)) result = REMOVE_WRITE_FAILED;
    if (result == REMOVE_OK) {
        uint32_t kept = 0;
        for (uint32_t i = 0; i < placed_count; i++) {
            if (!of_game[i] || (i != entry && !clear_slot(placed[i].slot))) {
                result = of_game[i] ? REMOVE_WRITE_FAILED : result;
                placed[kept++] = placed[i];
            }
        }
        placed_count = kept;
        changed = true;
    }
    free(of_game);
    xSemaphoreGive(store_lock);
    return result;
}
