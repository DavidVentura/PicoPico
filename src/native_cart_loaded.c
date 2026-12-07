#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "cart.h"
#include "cart_loaded.h"
#include "cart_storage.h"
#include "native_cart.h"
#include "rt.h"

// Carts for consoles that load them into RAM (cart_loaded.h): the installed ones are listed from the cart store,
// and loading one copies its image into memory it may run, then adds that memory's address to its own pointers
// and the console's functions' addresses to its imports.

// Where a listed cart's sections are in its file; the file is read again for each, as the ESP reads flash.
typedef struct {
    uint32_t section_offset[CART_SECTION_COUNT];
    uint16_t section_packed_len[CART_SECTION_COUNT];
} LoadedPlace;

static GameCart* catalogue;
static LoadedPlace* places;
static uint16_t catalogue_count;

static const rt_cart* cart;
static uint8_t* cart_memory;
static size_t cart_memory_size;

static bool header_of(const uint8_t* file, uint32_t size, CartLoadedHeader* header) {
    if (size < sizeof(*header)) return false;
    memcpy(header, file, sizeof(*header));
    return header->magic == CART_LOADED_MAGIC && header->image_size <= size - sizeof(*header) &&
           header->image_size <= header->memory_size;
}

// Before relocating, a pointer in the image holds its image offset (its address at a load address of 0), so
// listing a cart reads its assets in place. Whether an offset leaves room for `len` bytes of the image after it:
static bool in_image(uintptr_t offset, uint32_t len, const CartLoadedHeader* header) {
    return offset <= header->image_size && len <= header->image_size - offset;
}

static void read_string(const uint8_t* image, uintptr_t offset, const CartLoadedHeader* header, char* dst, size_t size) {
    size_t available = header->image_size - offset;
    size_t len = strnlen((const char*)image + offset, available < size - 1 ? available : size - 1);
    memcpy(dst, image + offset, len);
    dst[len] = 0;
}

// what the menu and loader need from a cart's assets; false when it isn't a cart file this console can read
static bool catalogue_entry(const uint8_t* file, uint32_t size, GameCart* entry, LoadedPlace* place) {
    CartLoadedHeader header;
    if (!header_of(file, size, &header) || !in_image(header.assets, sizeof(CartAssets), &header)) return false;
    const uint8_t* image = file + sizeof(header);
    CartAssets assets;
    memcpy(&assets, image + header.assets, sizeof(assets));
    uintptr_t name = (uintptr_t)assets.name, author = (uintptr_t)assets.author, version = (uintptr_t)assets.version;
    uintptr_t filename = (uintptr_t)assets.filename;
    if (!in_image(name, 1, &header) || !in_image(author, 1, &header) || !in_image(version, 1, &header) ||
        !in_image(filename, 1, &header)) {
        return false;
    }
    read_string(image, name, &header, entry->name, sizeof(entry->name));
    read_string(image, author, &header, entry->author, sizeof(entry->author));
    read_string(image, version, &header, entry->version, sizeof(entry->version));
    read_string(image, filename, &header, entry->filename, sizeof(entry->filename));
    for (uint8_t k = 0; k < CART_SECTION_COUNT; k++) {
        const CartSection* section = &assets.sections[k];
        uintptr_t data = (uintptr_t)section->data;
        // nothing unpacks to more than the sprite sheet
        if (!in_image(data, section->packed_len, &header) || section->len > 0x2000) return false;
        place->section_offset[k] = sizeof(header) + data;
        place->section_packed_len[k] = section->packed_len;
        entry->section_len[k] = section->len;
    }
    // built against another console API, or for another machine, it would call the wrong functions
    entry->runnable = header.abi == cart_abi;
    return true;
}

bool cart_catalogue_init(void) {
    free(catalogue);
    free(places);
    catalogue_count = 0;
    uint32_t count;
    CartStoreEntry* stored = cart_store_list(&count);
    catalogue = calloc(count + 1, sizeof(GameCart));
    places = calloc(count + 1, sizeof(LoadedPlace));
    assert(catalogue != NULL && places != NULL);
    for (uint32_t i = 0; i < count; i++) {
        GameCart* entry = &catalogue[catalogue_count];
        snprintf(entry->id, sizeof(entry->id), "%s", stored[i].id);
        snprintf(entry->game, sizeof(entry->game), "%s", stored[i].game);
        uint32_t size;
        uint8_t* file = cart_store_read(entry->id, &size);
        bool readable = file != NULL && catalogue_entry(file, size, entry, &places[catalogue_count]);
        free(file);
        if (!readable) {
            printf("%s isn't a cart file this console can read; skipped\n", entry->id);
            *entry = (GameCart){0};
            continue;
        }
        catalogue_count++;
    }
    free(stored);
    return true;
}

bool cart_catalogue_changed(void) {
    return cart_store_take_changed();
}

uint16_t cart_count(void) {
    return catalogue_count;
}

const GameCart* cart_at(uint16_t i) {
    assert(i < catalogue_count);
    return &catalogue[i];
}

static uint16_t catalogue_index(const GameCart* c) {
    size_t i = c - catalogue;
    assert(i < catalogue_count);
    return i;
}

void cart_section_read(const GameCart* c, CartSectionKind kind, uint8_t* dst, uint16_t len) {
    const LoadedPlace* place = &places[catalogue_index(c)];
    uint16_t section_len = c->section_len[kind];
    uint16_t n = len < section_len ? len : section_len;
    if (n > 0) {
        uint32_t size;
        uint8_t* file = cart_store_read(c->id, &size);
        // listed from this very file, which only installing or removing changes, and they list carts again
        assert(file != NULL);
        // a section that fits inflates straight into place; a longer one, which pico-8 cuts short, through a copy
        bool fits = n == section_len;
        uint8_t* whole = fits ? dst : malloc(section_len);
        assert(whole != NULL);
        uLongf inflated = section_len;
        int result = uncompress(whole, &inflated, file + place->section_offset[kind], place->section_packed_len[kind]);
        assert(result == Z_OK && inflated == section_len);
        if (!fits) {
            memcpy(dst, whole, n);
            free(whole);
        }
        free(file);
    }
    memset(dst + n, 0, len - n);
}

static bool read_uleb(const uint8_t** at, const uint8_t* end, uint32_t* out) {
    uint32_t value = 0;
    for (uint8_t shift = 0; shift < 32; shift += 7) {
        if (*at >= end) return false;
        uint8_t byte = *(*at)++;
        value |= (uint32_t)(byte & 0x7f) << shift;
        if (!(byte & 0x80)) {
            *out = value;
            return true;
        }
    }
    return false;
}

// Relocates the image at `memory` for where it is; false for a list that doesn't fit the image, which the
// header's checks can't catch.
static bool relocate(uint8_t* memory, const CartLoadedHeader* header, const uint8_t* lists, const uint8_t* end) {
    const uintptr_t base = (uintptr_t)memory;
    uint32_t offset = 0, gap;
    for (uint32_t i = 0; i < header->word_count; i++) {
        if (!read_uleb(&lists, end, &gap)) return false;
        offset += gap * sizeof(uintptr_t);
        if (!in_image(offset, sizeof(uintptr_t), header)) return false;
        uintptr_t word;
        memcpy(&word, memory + offset, sizeof(word));
        word += base;
        memcpy(memory + offset, &word, sizeof(word));
    }
    offset = 0;
    for (uint32_t i = 0; i < header->import_count; i++) {
        uint32_t index;
        if (!read_uleb(&lists, end, &gap) || !read_uleb(&lists, end, &index)) return false;
        offset += gap * sizeof(uintptr_t);
        if (!in_image(offset, sizeof(uintptr_t), header) || index >= cart_import_count) return false;
        uintptr_t word;
        memcpy(&word, memory + offset, sizeof(word));
        word += (uintptr_t)cart_imports[index];
        memcpy(memory + offset, &word, sizeof(word));
    }
    return true;
}

bool native_cart_load(const GameCart* c) {
    assert(cart == NULL);
    assert(c->runnable);
    uint32_t size;
    uint8_t* file = cart_store_read(c->id, &size);
    CartLoadedHeader header;
    if (file == NULL || !header_of(file, size, &header)) {
        free(file);
        return false;
    }
    cart_memory_size = header.memory_size;
    // zeroed, which is the bss
    cart_memory = cart_code_alloc(cart_memory_size);
    if (cart_memory == NULL) {
        free(file);
        printf("%s: no memory to run it from\n", c->id);
        return false;
    }
    memcpy(cart_memory, file + sizeof(header), header.image_size);
    const uint8_t* lists = file + sizeof(header) + ((header.image_size + 3) & ~3u);
    bool relocated = lists <= file + size && relocate(cart_memory, &header, lists, file + size);
    free(file);
    if (!relocated) {
        cart_code_free(cart_memory, cart_memory_size);
        cart_memory = NULL;
        printf("%s: its relocations don't fit its image\n", c->id);
        return false;
    }
    cart_code_ready(cart_memory, cart_memory_size);
    const rt_cart* (*entry)(void) = (const rt_cart* (*)(void))(cart_memory + header.entry);
    cart = entry();
    cart->run_main();
    return true;
}

void native_cart_unload(void) {
    rt_reset();
    cart_code_free(cart_memory, cart_memory_size);
    cart_memory = NULL;
    cart = NULL;
}

bool native_cart_has(CartEntry entry) {
    return cart->has_entry(entry);
}

void native_cart_call(CartEntry entry) {
    cart->call_entry(entry);
}
