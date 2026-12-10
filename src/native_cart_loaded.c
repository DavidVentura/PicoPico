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

static bool header_of(CartStoreFile* file, uint32_t size, CartLoadedHeader* header) {
    if (size < CART_LOADED_IMAGE_AT || !cart_store_file_read(file, 0, header, sizeof(*header))) return false;
    return header->magic == CART_LOADED_MAGIC && header->image_size <= size - CART_LOADED_IMAGE_AT &&
           header->image_size <= header->memory_size;
}

// Before relocating, a pointer in the image holds its image offset (its address at a load address of 0). Whether
// an offset leaves room for `len` bytes of the image after it:
static bool in_image(uintptr_t offset, uint32_t len, const CartLoadedHeader* header) {
    return offset <= header->image_size && len <= header->image_size - offset;
}

// the store checked each cart's listing when it went in
bool cart_catalogue_init(void) {
    free(catalogue);
    free(places);
    uint32_t count;
    CartLoadedStored* stored = cart_store_list_loaded(&count);
    assert(count <= UINT16_MAX);
    catalogue = calloc(count + 1, sizeof(GameCart));
    places = calloc(count + 1, sizeof(LoadedPlace));
    assert(catalogue != NULL && places != NULL);
    for (uint32_t i = 0; i < count; i++) {
        const CartListing* listing = &stored[i].listing;
        GameCart* entry = &catalogue[i];
        snprintf(entry->id, sizeof(entry->id), "%s", stored[i].entry.id);
        snprintf(entry->game, sizeof(entry->game), "%s", stored[i].entry.game);
        snprintf(entry->name, sizeof(entry->name), "%s", listing->name);
        snprintf(entry->author, sizeof(entry->author), "%s", listing->author);
        snprintf(entry->version, sizeof(entry->version), "%s", listing->version);
        snprintf(entry->filename, sizeof(entry->filename), "%s", listing->filename);
        for (uint8_t k = 0; k < CART_SECTION_COUNT; k++) {
            places[i].section_offset[k] = listing->section_offset[k];
            places[i].section_packed_len[k] = listing->section_packed_len[k];
            entry->section_len[k] = listing->section_len[k];
        }
        // built against another console API, or for another machine, it would call the wrong functions
        entry->runnable = stored[i].abi == cart_abi;
    }
    catalogue_count = count;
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
        CartStoreFile* file = cart_store_file_open(c->id, &size);
        uint8_t* packed = malloc(place->section_packed_len[kind]);
        // listed from this very file, which only installing or removing changes, and they list carts again
        assert(file != NULL && packed != NULL);
        bool read = cart_store_file_read(file, place->section_offset[kind], packed, place->section_packed_len[kind]);
        cart_store_file_close(file);
        assert(read);
        // a section that fits inflates straight into place; a longer one, which pico-8 cuts short, through a copy
        bool fits = n == section_len;
        uint8_t* whole = fits ? dst : malloc(section_len);
        assert(whole != NULL);
        uLongf inflated = section_len;
        int result = uncompress(whole, &inflated, packed, place->section_packed_len[kind]);
        assert(result == Z_OK && inflated == section_len);
        if (!fits) {
            memcpy(dst, whole, n);
            free(whole);
        }
        free(packed);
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

// The functions' names at the end of the file (cart_file.py --symbols); false for a section that doesn't hold
// together or names a function outside the image.
static bool name_functions(CartStoreFile* file, uint32_t size, const CartLoadedHeader* header, uint32_t lists_at) {
    if (header->symbols_at < lists_at || header->symbols_at > size) return false;
    uint32_t len = size - header->symbols_at;
    uint8_t* section = malloc(len + 1);
    assert(section != NULL);
    // a name running to the end of the file stops at this NUL, but then its section doesn't hold together
    section[len] = 0;
    uint32_t count;
    if (!cart_store_file_read(file, header->symbols_at, section, len) || len < sizeof(count)) {
        free(section);
        return false;
    }
    memcpy(&count, section, sizeof(count));
    const uint32_t entry_len = 2 * sizeof(uint32_t);
    // each takes more than its two words, so a count past this doesn't fit
    if (count > len / entry_len) {
        free(section);
        return false;
    }
    CartSymbol* symbols = malloc((count + 1) * sizeof(CartSymbol));
    assert(symbols != NULL);
    uint32_t at = sizeof(count), i = 0;
    for (; i < count; i++) {
        if (len - at < entry_len + 1) break;
        CartSymbol* symbol = &symbols[i];
        memcpy(&symbol->offset, section + at, sizeof(symbol->offset));
        memcpy(&symbol->size, section + at + sizeof(uint32_t), sizeof(symbol->size));
        symbol->name = (const char*)section + at + entry_len;
        at += entry_len + strlen(symbol->name) + 1;
        if (at > len || !in_image(symbol->offset, symbol->size, header)) break;
    }
    bool whole = i == count;
    if (whole) cart_code_named(cart_memory, symbols, count);
    free(symbols);
    free(section);
    return whole;
}

// the image straight into the memory it runs from, then the lists to relocate it with
static bool load_image(CartStoreFile* file, uint32_t size, const CartLoadedHeader* header, const char* id) {
    if (!cart_store_file_read(file, CART_LOADED_IMAGE_AT, cart_memory, header->image_size)) return false;
    uint32_t lists_at = CART_LOADED_IMAGE_AT + ((header->image_size + 3) & ~3u);
    if (lists_at > size) return false;
    uint32_t lists_len = size - lists_at;
    uint8_t* lists = malloc(lists_len > 0 ? lists_len : 1);
    assert(lists != NULL);
    bool relocated = cart_store_file_read(file, lists_at, lists, lists_len) &&
                     relocate(cart_memory, header, lists, lists + lists_len);
    free(lists);
    if (!relocated) {
        printf("%s: its relocations don't fit its image\n", id);
        return false;
    }
    if (header->symbols_at != 0 && !name_functions(file, size, header, lists_at)) {
        printf("%s: its functions' names don't fit its file\n", id);
        return false;
    }
    return true;
}

bool native_cart_load(const GameCart* c) {
    assert(cart == NULL);
    assert(c->runnable);
    uint32_t size;
    CartStoreFile* file = cart_store_file_open(c->id, &size);
    if (file == NULL) return false;
    CartLoadedHeader header;
    if (!header_of(file, size, &header)) {
        cart_store_file_close(file);
        return false;
    }
    cart_memory_size = header.memory_size;
    // zeroed, which is the bss
    cart_memory = cart_code_alloc(cart_memory_size);
    if (cart_memory == NULL) {
        cart_store_file_close(file);
        printf("%s: no memory to run it from\n", c->id);
        return false;
    }
    bool loaded = load_image(file, size, &header, c->id);
    cart_store_file_close(file);
    if (!loaded) {
        cart_code_free(cart_memory, cart_memory_size);
        cart_memory = NULL;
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
