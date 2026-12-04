#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "cart_store.h"

static const char* TAG = "cart_store";

// the first word of the vector is its ABI hash (scripts/cart_vector.py)
extern const uint32_t cart_vector[];

#define DIR_CAPACITY ((CART_DIR_SIZE - sizeof(cart_dir_header)) / sizeof(cart_dir_entry))
#define DIR3_CAPACITY ((CART_DIR_SIZE - sizeof(cart_dir_header)) / sizeof(cart_dir3_entry))
#define FILES_START (CART_DIR_SIZE * CART_DIR_COPIES)
// what cart_file.py writes after the image
#define RELOC_MAGIC 0x324C4552

static const esp_partition_t* partition;
// the current directory, which installing and removing replace; guarded by store_lock, as the console's task
// changes it while the game's reads it
static SemaphoreHandle_t store_lock;
static cart_dir_entry* entries;
static uint32_t entry_count;
static uint32_t dir_seq;
static uint8_t dir_copy;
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

// What a directory copy's entries are like in one of the formats it can be in.
typedef struct {
    uint32_t magic;
    size_t entry_size;
    uint32_t capacity;
} DirFormat;

static const DirFormat DIR4 = {CART_DIR_MAGIC, sizeof(cart_dir_entry), DIR_CAPACITY};
static const DirFormat DIR3 = {CART_DIR3_MAGIC, sizeof(cart_dir3_entry), DIR3_CAPACITY};

// a directory copy's entries, if it's whole and in this format
static void* read_copy(uint8_t copy, const DirFormat* format, cart_dir_header* header) {
    ESP_ERROR_CHECK(esp_partition_read(partition, copy * CART_DIR_SIZE, header, sizeof(*header)));
    if (header->magic != format->magic || header->count > format->capacity) return NULL;
    uint8_t* read = calloc(header->count + 1, format->entry_size);
    assert(read != NULL);
    ESP_ERROR_CHECK(esp_partition_read(partition, copy * CART_DIR_SIZE + sizeof(*header), read,
                                       header->count * format->entry_size));
    if (crc32(0, read, header->count * format->entry_size) != header->crc) {
        free(read);
        return NULL;
    }
    return read;
}

// The current copy in this format, its entries and which copy it is; NULL when neither copy is whole in it.
static void* read_current(const DirFormat* format, cart_dir_header* header, uint8_t* copy) {
    cart_dir_header headers[CART_DIR_COPIES];
    void* copies[CART_DIR_COPIES];
    for (uint8_t c = 0; c < CART_DIR_COPIES; c++) copies[c] = read_copy(c, format, &headers[c]);
    int8_t current = -1;
    for (uint8_t c = 0; c < CART_DIR_COPIES; c++) {
        if (copies[c] != NULL && (current < 0 || headers[c].seq > headers[current].seq)) current = c;
    }
    for (uint8_t c = 0; c < CART_DIR_COPIES; c++) {
        if (c != current) free(copies[c]);
    }
    if (current < 0) return NULL;
    *header = headers[current];
    *copy = current;
    return copies[current];
}

static bool write_directory(cart_dir_entry* next, uint32_t count);

// A console whose store was filled before carts named their game: each cart becomes a game of its own, which is
// what every cart was, and the directory is written again in DIR4. The DIR3 copy stays as it is until a later
// change overwrites it, so a write that fails here loses nothing: the next start converts it again.
static void migrate_dir3(cart_dir3_entry* old, const cart_dir_header* header, uint8_t copy) {
    if (header->count > DIR_CAPACITY) {
        ESP_LOGE(TAG, "the DIR3 directory holds %lu carts, more than a DIR4 one can (%u); erase the carts partition",
                 (unsigned long)header->count, (unsigned)DIR_CAPACITY);
        abort();
    }
    cart_dir_entry* converted = calloc(header->count + 1, sizeof(cart_dir_entry));
    assert(converted != NULL);
    for (uint32_t i = 0; i < header->count; i++) {
        converted[i] = (cart_dir_entry){.offset = old[i].offset, .size = old[i].size, .source_crc = old[i].source_crc};
        memcpy(converted[i].id, old[i].id, CART_ID_LEN);
        memcpy(converted[i].game, old[i].id, CART_ID_LEN);
    }
    free(old);
    dir_seq = header->seq;
    dir_copy = copy;
    if (write_directory(converted, header->count)) {
        ESP_LOGI(TAG, "converted the DIR3 directory's %lu carts to DIR4", (unsigned long)header->count);
        return;
    }
    ESP_LOGE(TAG, "writing the converted directory failed; the carts stay listed from the DIR3 one");
    entries = converted;
    entry_count = header->count;
}

bool cart_store_open(void) {
    partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "carts");
    if (partition == NULL) {
        ESP_LOGE(TAG, "no carts partition");
        return false;
    }
    // so an offset in the partition is the same offset in a flash page
    assert(partition->address % CART_PAGE_SIZE == 0);
    store_lock = xSemaphoreCreateMutex();
    assert(store_lock != NULL);
    cart_dir_header header;
    uint8_t copy;
    // opened again, as a test starting the console over does, the directory read before is replaced
    free(entries);
    entries = read_current(&DIR4, &header, &copy);
    if (entries != NULL) {
        entry_count = header.count;
        dir_seq = header.seq;
        dir_copy = copy;
        return true;
    }
    cart_dir3_entry* old = read_current(&DIR3, &header, &copy);
    if (old != NULL) {
        migrate_dir3(old, &header, copy);
        return true;
    }
    // a new console, or one whose directory is from a format older than DIR3: no carts yet, and the first install
    // writes copy 0, as if copy 1 were current
    ESP_LOGW(TAG, "the carts partition holds no directory; starting with no carts");
    entries = calloc(1, sizeof(cart_dir_entry));
    assert(entries != NULL);
    entry_count = 0;
    dir_seq = 0;
    dir_copy = CART_DIR_COPIES - 1;
    return true;
}

const esp_partition_t* cart_store_partition(void) {
    return partition;
}

cart_dir_entry* cart_store_entries(uint32_t* count) {
    xSemaphoreTake(store_lock, portMAX_DELAY);
    cart_dir_entry* copy = malloc((entry_count + 1) * sizeof(cart_dir_entry));
    assert(copy != NULL);
    memcpy(copy, entries, entry_count * sizeof(cart_dir_entry));
    *count = entry_count;
    xSemaphoreGive(store_lock);
    return copy;
}

CartStoreEntry* cart_store_list(uint32_t* count) {
    cart_dir_entry* dir = cart_store_entries(count);
    CartStoreEntry* list = malloc((*count + 1) * sizeof(CartStoreEntry));
    assert(list != NULL);
    for (uint32_t i = 0; i < *count; i++) {
        list[i] = (CartStoreEntry){.size = dir[i].size, .source_crc = dir[i].source_crc};
        memcpy(list[i].id, dir[i].id, CART_ID_LEN);
        memcpy(list[i].game, dir[i].game, CART_ID_LEN);
    }
    free(dir);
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

// Writes a new directory to the copy not in use and makes it current; store_lock held.
static bool write_directory(cart_dir_entry* next, uint32_t count) {
    uint8_t copy = (dir_copy + 1) % CART_DIR_COPIES;
    cart_dir_header header = {
        .magic = CART_DIR_MAGIC,
        .seq = dir_seq + 1,
        .count = count,
        .crc = crc32(0, (const uint8_t*)next, count * sizeof(cart_dir_entry)),
    };
    if (esp_partition_erase_range(partition, copy * CART_DIR_SIZE, CART_DIR_SIZE) != ESP_OK) return false;
    if (esp_partition_write(partition, copy * CART_DIR_SIZE + sizeof(header), next, count * sizeof(cart_dir_entry)) != ESP_OK) return false;
    // the header last: until it's written, this copy doesn't count
    if (esp_partition_write(partition, copy * CART_DIR_SIZE, &header, sizeof(header)) != ESP_OK) return false;
    free(entries);
    entries = next;
    entry_count = count;
    dir_seq = header.seq;
    dir_copy = copy;
    changed = true;
    return true;
}

static int compare_offsets(const void* a, const void* b) {
    uint32_t x = ((const cart_dir_entry*)a)->offset, y = ((const cart_dir_entry*)b)->offset;
    return x < y ? -1 : x > y;
}

// The first gap among these carts the file fits in, where its image also fits its windows from where it lands in
// its page. Every cart owns whole sectors, so erasing one's never touches another.
static bool find_gap(const cart_dir_entry* placed, uint32_t count, uint32_t size, uint32_t image_size, uint32_t* found) {
    cart_dir_entry* sorted = malloc((count + 1) * sizeof(cart_dir_entry));
    assert(sorted != NULL);
    memcpy(sorted, placed, count * sizeof(cart_dir_entry));
    qsort(sorted, count, sizeof(cart_dir_entry), compare_offsets);
    uint32_t cursor = FILES_START;
    bool ok = false;
    for (uint32_t i = 0; i <= count && !ok; i++) {
        uint32_t gap_end = i < count ? sorted[i].offset : partition->size;
        for (uint32_t at = cursor; at + size <= gap_end; at += CART_IMAGE_ALIGN) {
            if (at % CART_PAGE_SIZE + image_size <= CART_IMAGE_MAX) {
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

// whether the fixups are well formed and stay inside the image, every one of them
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
    cart_dir_entry* placed = malloc((entry_count + count + 1) * sizeof(cart_dir_entry));
    assert(placed != NULL);
    memcpy(placed, entries, entry_count * sizeof(cart_dir_entry));
    uint32_t placed_count = entry_count;
    bool fits = true;
    for (uint32_t c = 0; c < count && fits; c++) {
        uint32_t offset = 0;
        fits = find_gap(placed, placed_count, carts[c].size, carts[c].image_size, &offset);
        uint32_t kept = 0;
        for (uint32_t i = 0; i < placed_count; i++) {
            if (strncmp(placed[i].id, carts[c].id, CART_ID_LEN) != 0) placed[kept++] = placed[i];
        }
        fits &= kept < DIR_CAPACITY;
        placed[kept] = (cart_dir_entry){.offset = offset, .size = carts[c].size};
        strncpy(placed[kept].id, carts[c].id, CART_ID_LEN);
        placed_count = kept + 1;
    }
    free(placed);
    xSemaphoreGive(store_lock);
    return fits;
}

CartInstallResult cart_store_install(const char* id, const char* game, uint8_t* file, uint32_t size, uint32_t* offset) {
    if (size < sizeof(cart_image_header) || (uintptr_t)file % 4 != 0) return INSTALL_NOT_A_CART;
    const cart_image_header* header = (const cart_image_header*)file;
    if (header->magic != CART_MAGIC || header->link_offset != 0 || header->image_size > size) return INSTALL_NOT_A_CART;
    if (header->abi != cart_vector[0]) return INSTALL_OUTDATED;
    Fixups fixups;
    if (!read_fixups(file, size, header->image_size, &fixups)) return INSTALL_NOT_A_CART;
    if (strlen(id) >= CART_ID_LEN || strlen(game) >= CART_ID_LEN) return INSTALL_NOT_A_CART;
    // before placing it changes the file
    uint32_t source_crc = crc32(0, file, size);

    xSemaphoreTake(store_lock, portMAX_DELAY);
    CartInstallResult result = INSTALL_OK;
    // the old cart of this id stays where it is until the directory switches, so the new one goes elsewhere
    uint32_t kept = 0;
    cart_dir_entry* next = malloc((entry_count + 1) * sizeof(cart_dir_entry));
    assert(next != NULL);
    for (uint32_t i = 0; i < entry_count; i++) {
        if (strncmp(entries[i].id, id, CART_ID_LEN) != 0) next[kept++] = entries[i];
    }
    if (kept >= DIR_CAPACITY) {
        result = INSTALL_DIRECTORY_FULL;
    } else if (!find_gap(entries, entry_count, size, header->image_size, offset)) {
        result = INSTALL_NO_SPACE;
    } else if (!apply_fixups(file, &fixups, *offset % CART_PAGE_SIZE)) {
        result = INSTALL_NOT_A_CART;
    } else if (esp_partition_erase_range(partition, *offset, align_up(size, CART_IMAGE_ALIGN)) != ESP_OK ||
               esp_partition_write(partition, *offset, file, size) != ESP_OK || !written_as(*offset, file, size)) {
        result = INSTALL_WRITE_FAILED;
    } else {
        next[kept] = (cart_dir_entry){.offset = *offset, .size = size, .source_crc = source_crc};
        strncpy(next[kept].id, id, CART_ID_LEN);
        strncpy(next[kept].game, game, CART_ID_LEN);
        if (!write_directory(next, kept + 1)) result = INSTALL_WRITE_FAILED;
    }
    if (result != INSTALL_OK) free(next);
    xSemaphoreGive(store_lock);
    return result;
}

CartRemoveResult cart_store_remove_game(const char* game) {
    xSemaphoreTake(store_lock, portMAX_DELAY);
    cart_dir_entry* next = malloc((entry_count + 1) * sizeof(cart_dir_entry));
    assert(next != NULL);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < entry_count; i++) {
        if (strncmp(entries[i].game, game, CART_ID_LEN) != 0) next[kept++] = entries[i];
    }
    CartRemoveResult result = REMOVE_OK;
    // the freed space is simply not in the directory any more, and is erased when something is installed there
    if (kept == entry_count) {
        result = REMOVE_NOT_FOUND;
    } else if (!write_directory(next, kept)) {
        result = REMOVE_WRITE_FAILED;
    }
    if (result != REMOVE_OK) free(next);
    xSemaphoreGive(store_lock);
    return result;
}

