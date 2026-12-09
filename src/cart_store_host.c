// The cart store on a PC or a 3DS: a directory holding each installed cart's file as <id>.cart, and carts.bin
// listing them with what the menu shows of each (CartLoadedStored), so listing them opens no other file: on a 3DS's
// SD card opening a file costs about as much as reading a whole small one. The directory is PICOPICO_STORE, or the build's own, which starts empty
// like a new console; its size is PICOPICO_STORE_KB, so running out of room can be tried.
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <zlib.h>
#include "cart_loaded.h"
#include "cart_storage.h"

// a build can size the store to its console
#ifndef HOST_STORE_DEFAULT_KB
#define HOST_STORE_DEFAULT_KB 8192
#endif
#define HOST_STORE_INDEX "carts.bin"
// the index's magic, then its count of records, as scripts/host_store.py writes them too
#define HOST_STORE_INDEX_MAGIC 0x31534350  // "PCS1"
_Static_assert(sizeof(CartLoadedStored) == 264, "scripts/host_store.py writes the records as RECORD");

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

static bool listing_strings_end(const CartListing* listing) {
    return memchr(listing->name, 0, sizeof(listing->name)) != NULL &&
           memchr(listing->author, 0, sizeof(listing->author)) != NULL &&
           memchr(listing->version, 0, sizeof(listing->version)) != NULL &&
           memchr(listing->filename, 0, sizeof(listing->filename)) != NULL;
}

CartLoadedStored* cart_store_list_loaded(uint32_t* count) {
    char path[512];
    host_store_path(path, sizeof(path), HOST_STORE_INDEX);
    *count = 0;
    FILE* index = fopen(path, "rb");
    // a directory without an index holds no carts yet
    if (index == NULL) return malloc(sizeof(CartLoadedStored));
    uint32_t head[2];
    // the index is the store's own; one it didn't write is a bug or tampering
    assert(fread(head, sizeof(head), 1, index) == 1 && head[0] == HOST_STORE_INDEX_MAGIC);
    CartLoadedStored* stored = malloc((head[1] + 1) * sizeof(CartLoadedStored));
    assert(stored != NULL);
    assert(fread(stored, sizeof(CartLoadedStored), head[1], index) == head[1] && fgetc(index) == EOF);
    fclose(index);
    for (uint32_t i = 0; i < head[1]; i++) {
        const CartStoreEntry* entry = &stored[i].entry;
        assert(memchr(entry->id, 0, CART_ID_LEN) != NULL && memchr(entry->game, 0, CART_ID_LEN) != NULL);
        assert(host_store_id_ok(entry->id) && host_store_id_ok(entry->game) && listing_strings_end(&stored[i].listing));
    }
    *count = head[1];
    return stored;
}

CartStoreEntry* cart_store_list(uint32_t* count) {
    CartLoadedStored* stored = cart_store_list_loaded(count);
    CartStoreEntry* entries = malloc((*count + 1) * sizeof(CartStoreEntry));
    assert(entries != NULL);
    for (uint32_t i = 0; i < *count; i++) entries[i] = stored[i].entry;
    free(stored);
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
    if (!written) return false;
    if (rename(temporary, path) == 0) return true;
    // the 3DS's SD card doesn't rename over a file, so there the old one goes first; power lost between the two
    // loses that file, which installing the game again puts back. libctru reports that rename as ENOENT, as it
    // does a missing directory, so whether there's an old one is asked of the card.
    struct stat old;
    if (stat(path, &old) != 0) return false;
    return remove(path) == 0 && rename(temporary, path) == 0;
}

static bool host_store_write_index(const CartLoadedStored* stored, uint32_t count) {
    size_t len = 2 * sizeof(uint32_t) + count * sizeof(CartLoadedStored);
    uint8_t* index = malloc(len);
    assert(index != NULL);
    const uint32_t head[2] = {HOST_STORE_INDEX_MAGIC, count};
    memcpy(index, head, sizeof(head));
    memcpy(index + sizeof(head), stored, count * sizeof(CartLoadedStored));
    bool written = host_store_write(HOST_STORE_INDEX, index, len);
    free(index);
    return written;
}

// whether a file is a cart this console can list and load: a whole header and listing, its strings ended, the
// image within the file and the sections within the image
static bool cart_loaded_parse(const uint8_t* file, uint32_t size, CartLoadedHeader* header, CartListing* listing) {
    if (size < CART_LOADED_IMAGE_AT) return false;
    memcpy(header, file, sizeof(*header));
    memcpy(listing, file + sizeof(*header), sizeof(*listing));
    if (header->magic != CART_LOADED_MAGIC || header->image_size > size - CART_LOADED_IMAGE_AT) return false;
    if (header->image_size > header->memory_size || !listing_strings_end(listing)) return false;
    uint32_t image_end = CART_LOADED_IMAGE_AT + header->image_size;
    for (uint8_t k = 0; k < CART_SECTION_COUNT; k++) {
        uint32_t at = listing->section_offset[k];
        // nothing unpacks to more than the sprite sheet
        if (at < CART_LOADED_IMAGE_AT || at > image_end || listing->section_packed_len[k] > image_end - at ||
            listing->section_len[k] > 0x2000) {
            return false;
        }
    }
    return true;
}

CartInstallResult cart_store_add(const char* id, const char* game, uint8_t* file, uint32_t size) {
    CartLoadedHeader header;
    CartListing listing;
    if (!host_store_id_ok(id) || !host_store_id_ok(game) || !cart_loaded_parse(file, size, &header, &listing)) {
        return INSTALL_NOT_A_CART;
    }
    if (header.abi != cart_abi) return INSTALL_OUTDATED;
    CartPlacement placement = {id, size, header.image_size};
    if (!cart_store_fits(&placement, 1)) return INSTALL_NO_SPACE;
    char name[CART_ID_LEN + 8];
    snprintf(name, sizeof(name), "%s.cart", id);
    if (!host_store_write(name, file, size)) return INSTALL_WRITE_FAILED;
    uint32_t count;
    CartLoadedStored* stored = cart_store_list_loaded(&count);
    CartLoadedStored* next = malloc((count + 1) * sizeof(CartLoadedStored));
    assert(next != NULL);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (strcmp(stored[i].entry.id, id) != 0) next[kept++] = stored[i];
    }
    next[kept] = (CartLoadedStored){
        .entry = {.size = size, .source_crc = cart_store_crc32(file, size)},
        .abi = header.abi,
        .listing = listing,
    };
    snprintf(next[kept].entry.id, sizeof(next[kept].entry.id), "%s", id);
    snprintf(next[kept].entry.game, sizeof(next[kept].entry.game), "%s", game);
    bool written = host_store_write_index(next, kept + 1);
    free(stored);
    free(next);
    if (!written) return INSTALL_WRITE_FAILED;
    host_store_changed = true;
    return INSTALL_OK;
}

CartRemoveResult cart_store_remove_game(const char* game) {
    uint32_t count;
    CartLoadedStored* stored = cart_store_list_loaded(&count);
    CartLoadedStored* kept_stored = malloc((count + 1) * sizeof(CartLoadedStored));
    assert(kept_stored != NULL);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (strcmp(stored[i].entry.game, game) != 0) kept_stored[kept++] = stored[i];
    }
    bool written = kept < count && host_store_write_index(kept_stored, kept);
    free(kept_stored);
    if (kept == count || !written) {
        free(stored);
        return kept == count ? REMOVE_NOT_FOUND : REMOVE_WRITE_FAILED;
    }
    for (uint32_t i = 0; i < count; i++) {
        if (strcmp(stored[i].entry.game, game) != 0) continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s.cart", host_store_dir(), stored[i].entry.id);
        // the index no longer lists it, so a file left behind is only wasted space
        remove(path);
    }
    free(stored);
    host_store_changed = true;
    return REMOVE_OK;
}

struct CartStoreFile {
    FILE* file;
    uint32_t size;
};

CartStoreFile* cart_store_file_open(const char* id, uint32_t* size) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.cart", host_store_dir(), id);
    FILE* in = fopen(path, "rb");
    if (in == NULL) return NULL;
    long length = fseek(in, 0, SEEK_END) == 0 ? ftell(in) : -1;
    if (length < 0 || length > UINT32_MAX) {
        fclose(in);
        return NULL;
    }
    CartStoreFile* file = malloc(sizeof(*file));
    assert(file != NULL);
    *file = (CartStoreFile){.file = in, .size = (uint32_t)length};
    *size = file->size;
    return file;
}

bool cart_store_file_read(CartStoreFile* file, uint32_t offset, void* dst, uint32_t len) {
    if (offset > file->size || len > file->size - offset) return false;
    if (len == 0) return true;
    return fseek(file->file, offset, SEEK_SET) == 0 && fread(dst, 1, len, file->file) == len;
}

void cart_store_file_close(CartStoreFile* file) {
    fclose(file->file);
    free(file);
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
