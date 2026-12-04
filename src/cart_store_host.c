// The cart store on a PC: a directory holding each installed cart's file as <id>.cart, and carts.txt listing
// them, a line of "id game size crc" each. Stores from before carts named their game have lines of "id size crc",
// read as carts that are their own game, and written in the new form with the next change. The directory is
// PICOPICO_STORE, or the build's own, which starts empty like a new console; its size is PICOPICO_STORE_KB, so
// running out of room can be tried.
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <zlib.h>
#include "cart_loaded.h"
#include "cart_storage.h"

#define HOST_STORE_DEFAULT_KB 8192
#define HOST_STORE_INDEX "carts.txt"

static bool host_store_changed;

static const char* host_store_dir(void) {
    const char* dir = getenv("PICOPICO_STORE");
    return dir ? dir : PICOPICO_STORE_DIR;
}

static void host_store_path(char* out, size_t size, const char* file) {
    snprintf(out, size, "%s/%s", host_store_dir(), file);
}

// ids become file names, so they're kept to what can't reach outside the directory
static bool host_store_id_ok(const char* id) {
    if (id[0] == 0 || strlen(id) >= CART_ID_LEN) return false;
    for (const char* c = id; *c; c++) {
        bool ok = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-';
        if (!ok) return false;
    }
    return true;
}

CartStoreEntry* cart_store_list(uint32_t* count) {
    char path[512];
    host_store_path(path, sizeof(path), HOST_STORE_INDEX);
    uint32_t capacity = 16;
    CartStoreEntry* entries = malloc(capacity * sizeof(CartStoreEntry));
    assert(entries != NULL);
    *count = 0;
    FILE* index = fopen(path, "r");
    // a directory without an index holds no carts yet
    if (index == NULL) return entries;
    char line[3 * CART_ID_LEN];
    _Static_assert(CART_ID_LEN == 32, "the scan reads an id of up to 31 characters");
    while (fgets(line, sizeof(line), index) != NULL) {
        CartStoreEntry entry = {0};
        // the number of fields says the line's form: a size or a CRC can read as the game of a newer line
        char fields[4][CART_ID_LEN], extra;
        int read = sscanf(line, "%31s %31s %31s %31s %c", fields[0], fields[1], fields[2], fields[3], &extra);
        // the index is the store's own; one it didn't write is a bug or tampering
        assert(read == 3 || read == 4);
        const char* game = read == 4 ? fields[1] : fields[0];
        snprintf(entry.id, sizeof(entry.id), "%s", fields[0]);
        snprintf(entry.game, sizeof(entry.game), "%s", game);
        char* end;
        entry.size = strtoul(fields[read - 2], &end, 10);
        assert(*end == 0);
        entry.source_crc = strtoul(fields[read - 1], &end, 16);
        assert(*end == 0 && host_store_id_ok(entry.id) && host_store_id_ok(entry.game));
        if (*count == capacity) {
            capacity *= 2;
            entries = realloc(entries, capacity * sizeof(CartStoreEntry));
            assert(entries != NULL);
        }
        entries[(*count)++] = entry;
    }
    fclose(index);
    return entries;
}

uint32_t cart_store_capacity(void) {
    const char* kb = getenv("PICOPICO_STORE_KB");
    return (kb ? (uint32_t)atoi(kb) : HOST_STORE_DEFAULT_KB) * 1024;
}

static uint32_t host_store_used(void) {
    uint32_t count, used = 0;
    CartStoreEntry* entries = cart_store_list(&count);
    for (uint32_t i = 0; i < count; i++) used += entries[i].size;
    free(entries);
    return used;
}

// a file has no place it must go in a directory, so only the total counts, as it is while each goes in
bool cart_store_fits(const CartPlacement* carts, uint32_t count) {
    uint32_t stored_count;
    CartStoreEntry* stored = cart_store_list(&stored_count);
    uint32_t used = host_store_used();
    bool fits = true;
    for (uint32_t c = 0; c < count && fits; c++) {
        fits = used + carts[c].size <= cart_store_capacity();
        for (uint32_t i = 0; i < stored_count; i++) {
            if (strcmp(stored[i].id, carts[c].id) == 0) used -= stored[i].size;
        }
        used += carts[c].size;
    }
    free(stored);
    return fits;
}

// writes a file whole or not at all: to a temporary name, then renamed over the old one
static bool host_store_write(const char* file, const uint8_t* data, size_t size) {
    char path[512], temporary[520];
    host_store_path(path, sizeof(path), file);
    snprintf(temporary, sizeof(temporary), "%s.new", path);
    if (mkdir(host_store_dir(), 0755) != 0 && errno != EEXIST) return false;
    FILE* out = fopen(temporary, "wb");
    if (out == NULL) return false;
    bool written = fwrite(data, 1, size, out) == size;
    written &= fclose(out) == 0;
    return written && rename(temporary, path) == 0;
}

static bool host_store_write_index(const CartStoreEntry* entries, uint32_t count) {
    size_t capacity = count * (2 * CART_ID_LEN + 24) + 1, len = 0;
    char* text = malloc(capacity);
    assert(text != NULL);
    for (uint32_t i = 0; i < count; i++) {
        len += snprintf(text + len, capacity - len, "%s %s %" PRIu32 " %08" PRIx32 "\n", entries[i].id, entries[i].game,
                        entries[i].size, entries[i].source_crc);
    }
    bool written = host_store_write(HOST_STORE_INDEX, (const uint8_t*)text, len);
    free(text);
    return written;
}

CartInstallResult cart_store_add(const char* id, const char* game, uint8_t* file, uint32_t size) {
    CartLoadedHeader header;
    if (!host_store_id_ok(id) || !host_store_id_ok(game) || size < sizeof(header)) return INSTALL_NOT_A_CART;
    memcpy(&header, file, sizeof(header));
    if (header.magic != CART_LOADED_MAGIC || header.image_size > size - sizeof(header)) return INSTALL_NOT_A_CART;
    if (header.abi != cart_abi) return INSTALL_OUTDATED;
    CartPlacement placement = {id, size, header.image_size};
    if (!cart_store_fits(&placement, 1)) return INSTALL_NO_SPACE;
    char name[CART_ID_LEN + 8];
    snprintf(name, sizeof(name), "%s.cart", id);
    if (!host_store_write(name, file, size)) return INSTALL_WRITE_FAILED;
    uint32_t count;
    CartStoreEntry* entries = cart_store_list(&count);
    CartStoreEntry* next = malloc((count + 1) * sizeof(CartStoreEntry));
    assert(next != NULL);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (strcmp(entries[i].id, id) != 0) next[kept++] = entries[i];
    }
    next[kept] = (CartStoreEntry){.size = size, .source_crc = cart_store_crc32(file, size)};
    snprintf(next[kept].id, sizeof(next[kept].id), "%s", id);
    snprintf(next[kept].game, sizeof(next[kept].game), "%s", game);
    bool written = host_store_write_index(next, kept + 1);
    free(entries);
    free(next);
    if (!written) return INSTALL_WRITE_FAILED;
    host_store_changed = true;
    return INSTALL_OK;
}

CartRemoveResult cart_store_remove_game(const char* game) {
    uint32_t count;
    CartStoreEntry* entries = cart_store_list(&count);
    CartStoreEntry* kept_entries = malloc((count + 1) * sizeof(CartStoreEntry));
    assert(kept_entries != NULL);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (strcmp(entries[i].game, game) != 0) kept_entries[kept++] = entries[i];
    }
    bool written = kept < count && host_store_write_index(kept_entries, kept);
    free(kept_entries);
    if (kept == count || !written) {
        free(entries);
        return kept == count ? REMOVE_NOT_FOUND : REMOVE_WRITE_FAILED;
    }
    for (uint32_t i = 0; i < count; i++) {
        if (strcmp(entries[i].game, game) != 0) continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s.cart", host_store_dir(), entries[i].id);
        // the index no longer lists it, so a file left behind is only wasted space
        remove(path);
    }
    free(entries);
    host_store_changed = true;
    return REMOVE_OK;
}

uint8_t* cart_store_read(const char* id, uint32_t* size) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.cart", host_store_dir(), id);
    FILE* in = fopen(path, "rb");
    if (in == NULL) return NULL;
    fseek(in, 0, SEEK_END);
    long length = ftell(in);
    fseek(in, 0, SEEK_SET);
    uint8_t* data = malloc(length > 0 ? length : 1);
    assert(data != NULL);
    bool read = length > 0 && fread(data, 1, length, in) == (size_t)length;
    fclose(in);
    if (!read) {
        free(data);
        return NULL;
    }
    *size = length;
    return data;
}

uint32_t cart_store_crc32(const uint8_t* data, size_t len) {
    return crc32(0, data, len);
}

bool cart_store_take_changed(void) {
    bool was = host_store_changed;
    host_store_changed = false;
    return was;
}

uint32_t cart_store_abi(void) {
    return cart_abi;
}

void* bulk_alloc(size_t size) {
    return malloc(size);
}

bool inflate_exact(const uint8_t* packed, size_t packed_len, uint8_t* out, size_t len) {
    uLongf inflated = len;
    return uncompress(out, &inflated, packed, packed_len) == Z_OK && inflated == len;
}
