// The catalogue of carts the console can download, in scripts/serve_carts.py's binary format: for this firmware's
// console API, <url>/<abi>/index.bin says how many carts there are and links to the first page and to the page each
// starting letter is on, and each page lists carts with their covers and links to its neighbours. A cart file is
// <url>/<abi>/<id>.cart.
#include "cart_storage.h"
#include "network.h"

// a page is a few covers' worth, the index a few hundred bytes, a cart file a few hundred KB at most
#define CATALOGUE_INDEX_LIMIT (4 * 1024)
#define CATALOGUE_PAGE_LIMIT (128 * 1024)
#define CATALOGUE_CART_LIMIT (1024 * 1024)
#define CATALOGUE_FIELD_LEN 32

_Static_assert(STORE_ID_MAX == CATALOGUE_FIELD_LEN && STORE_NAME_MAX == CATALOGUE_FIELD_LEN,
               "a cart's id and name fill their fields with room for the NUL");
_Static_assert(STORE_ID_MAX == CART_ID_LEN, "catalogue ids are cart store ids");

// Reads a downloaded file front to back; any read past its end, or of a field that doesn't hold what it should,
// marks the whole file bad.
typedef struct {
    const uint8_t* data;
    uint32_t size, at;
    bool bad;
} Reader;

static const uint8_t* read_bytes(Reader* r, uint32_t n) {
    if (r->bad || n > r->size - r->at) {
        r->bad = true;
        return NULL;
    }
    const uint8_t* at = r->data + r->at;
    r->at += n;
    return at;
}

static uint32_t read_uint(Reader* r, uint8_t width) {
    const uint8_t* at = read_bytes(r, width);
    uint32_t value = 0;
    for (uint8_t i = 0; at != NULL && i < width; i++) value |= (uint32_t)at[i] << (8 * i);
    return value;
}

// a link the catalogue gave, relative to its directory: printable, and with no way out of it; empty for none
static void read_link(Reader* r, char out[STORE_LINK_MAX + 1]) {
    uint8_t len = read_uint(r, 1);
    const uint8_t* text = read_bytes(r, len);
    out[0] = 0;
    if (text == NULL || len > STORE_LINK_MAX) {
        r->bad = true;
        return;
    }
    for (uint8_t i = 0; i < len; i++) {
        if (text[i] <= ' ' || text[i] > '~') r->bad = true;
    }
    memcpy(out, text, len);
    out[len] = 0;
    if (len > 0 && (out[0] == '/' || strstr(out, "..") || strstr(out, "://"))) r->bad = true;
}

// a NUL-padded field, which must leave room for its NUL
static void read_field(Reader* r, char out[CATALOGUE_FIELD_LEN + 1]) {
    const uint8_t* field = read_bytes(r, CATALOGUE_FIELD_LEN);
    out[0] = 0;
    if (field == NULL) return;
    if (memchr(field, 0, CATALOGUE_FIELD_LEN) == NULL) {
        r->bad = true;
        return;
    }
    memcpy(out, field, CATALOGUE_FIELD_LEN);
    out[CATALOGUE_FIELD_LEN] = 0;
}

static bool read_magic(Reader* r, const char magic[4]) {
    const uint8_t* at = read_bytes(r, 4);
    if (at != NULL && memcmp(at, magic, 4) != 0) r->bad = true;
    return !r->bad;
}

static bool catalogue_url(char* out, size_t size, const char* file) {
    char base[CATALOGUE_URL_MAX];
    if (!network_catalogue_url(base, sizeof(base))) return false;
    snprintf(out, size, "%s/%08lx/%s", base, (unsigned long)cart_store_abi(), file);
    return true;
}

// fetches a catalogue file; on failure, why in *state
static bool catalogue_file(const char* file, uint32_t limit, HttpBody* body, StoreState* state) {
    char url[CATALOGUE_URL_MAX + STORE_LINK_MAX + 16];
    if (!catalogue_url(url, sizeof(url), file)) {
        *state = STORE_NO_CATALOGUE;
        return false;
    }
    switch (network_fetch(url, limit, body, NULL)) {
        case FETCH_OK: return true;
        case FETCH_FAILED: *state = STORE_NO_SERVER; return false;
        // the catalogue has no directory for this firmware's console API
        case FETCH_NOT_FOUND: *state = STORE_NOT_SERVED; return false;
        case FETCH_TOO_LARGE:
        case FETCH_NO_MEMORY: *state = STORE_FAILED; return false;
    }
    abort();
}

// an index.bin as downloaded; STORE_FAILED for one that doesn't read as one
StoreIndex catalogue_index_read(const uint8_t* data, uint32_t size) {
    StoreIndex index = {0};
    Reader r = {.data = data, .size = size};
    if (read_magic(&r, "PCI1")) {
        index.count = read_uint(&r, 2);
        read_link(&r, index.first);
        index.letter_count = read_uint(&r, 1);
        if (index.letter_count > STORE_LETTERS_MAX || index.first[0] == 0) r.bad = true;
    }
    index.letters = calloc(MAX(index.letter_count, 1), sizeof(StoreLetter));
    assert(index.letters != NULL);
    if (!r.bad) {
        for (uint8_t i = 0; !r.bad && i < index.letter_count; i++) {
            const uint8_t* letter = read_bytes(&r, 1);
            index.letters[i].letter = letter ? (char)*letter : 0;
            read_link(&r, index.letters[i].page);
            if (index.letters[i].page[0] == 0) r.bad = true;
        }
    }
    if (r.bad) {
        free(index.letters);
        return (StoreIndex){.state = STORE_FAILED};
    }
    index.state = STORE_READY;
    return index;
}

StoreIndex catalogue_index(void) {
    StoreIndex failed = {0};
    HttpBody body;
    if (!catalogue_file("index.bin", CATALOGUE_INDEX_LIMIT, &body, &failed.state)) return failed;
    StoreIndex index = catalogue_index_read(body.data, body.size);
    free(body.data);
    return index;
}

void catalogue_index_free(StoreIndex* index) {
    free(index->letters);
    *index = (StoreIndex){.state = STORE_FAILED};
}

void catalogue_page_free(StorePage* page) {
    for (uint8_t i = 0; i < page->count; i++) free(page->carts[i].cover);
    free(page->carts);
    *page = (StorePage){.state = STORE_FAILED};
}

// a cover: zlib of STORE_COVER_BYTES, or none for an empty one
static uint8_t* read_cover(Reader* r) {
    uint16_t len = read_uint(r, 2);
    const uint8_t* packed = read_bytes(r, len);
    if (packed == NULL || len == 0) return NULL;
    uint8_t* pixels = bulk_alloc(STORE_COVER_BYTES);
    assert(pixels != NULL);
    if (!inflate_exact(packed, len, pixels, STORE_COVER_BYTES)) {
        free(pixels);
        r->bad = true;
        return NULL;
    }
    return pixels;
}

// a page as downloaded; STORE_FAILED for one that doesn't read as one
StorePage catalogue_page_read(const uint8_t* data, uint32_t size) {
    StorePage page = {0};
    Reader r = {.data = data, .size = size};
    uint8_t count = 0;
    if (read_magic(&r, "PCP2")) {
        read_link(&r, page.prev);
        read_link(&r, page.next);
        count = read_uint(&r, 1);
    }
    page.carts = calloc(MAX(count, 1), sizeof(StoreCart));
    assert(page.carts != NULL);
    for (uint8_t i = 0; !r.bad && i < count; i++) {
        StoreCart* cart = &page.carts[page.count++];
        read_field(&r, cart->id);
        read_field(&r, cart->name);
        cart->size = read_uint(&r, 4);
        cart->image_size = read_uint(&r, 4);
        cart->crc32 = read_uint(&r, 4);
        if (cart->image_size > cart->size) r.bad = true;
        cart->cover = read_cover(&r);
        if (cart->id[0] == 0) r.bad = true;
    }
    if (r.bad) {
        catalogue_page_free(&page);
        return (StorePage){.state = STORE_FAILED};
    }
    page.state = STORE_READY;
    return page;
}

StorePage catalogue_page(const char* link) {
    StorePage failed = {0};
    HttpBody body;
    if (!catalogue_file(link, CATALOGUE_PAGE_LIMIT, &body, &failed.state)) return failed;
    StorePage page = catalogue_page_read(body.data, body.size);
    free(body.data);
    return page;
}

typedef enum { DOWNLOAD_OK, DOWNLOAD_FETCH, DOWNLOAD_DAMAGED, DOWNLOAD_INSTALL } DownloadResult;

typedef struct {
    DownloadResult result;
    FetchResult fetch;
    CartInstallResult install;
} DownloadStatus;

DownloadStatus catalogue_install_file(const StoreCart* cart, uint8_t* file, uint32_t size);

// downloads a cart the catalogue lists, checks it is the file the page describes, and installs it
DownloadStatus catalogue_install(const StoreCart* cart, void (*progress)(uint32_t got, uint32_t total)) {
    char file[CART_ID_LEN + 8];
    snprintf(file, sizeof(file), "%s.cart", cart->id);
    char url[CATALOGUE_URL_MAX + STORE_LINK_MAX + 16];
    assert(catalogue_url(url, sizeof(url), file));
    HttpBody body;
    FetchResult fetched = network_fetch(url, CATALOGUE_CART_LIMIT, &body, progress);
    if (fetched != FETCH_OK) return (DownloadStatus){DOWNLOAD_FETCH, fetched, INSTALL_OK};
    DownloadStatus status = catalogue_install_file(cart, body.data, body.size);
    free(body.data);
    return status;
}

// a downloaded cart file, once it's checked to be the one its page lists; the store may change `file`
DownloadStatus catalogue_install_file(const StoreCart* cart, uint8_t* file, uint32_t size) {
    if (size != cart->size || cart_store_crc32(file, size) != cart->crc32) {
        return (DownloadStatus){DOWNLOAD_DAMAGED, FETCH_OK, INSTALL_OK};
    }
    CartInstallResult installed = cart_store_add(cart->id, file, size);
    return (DownloadStatus){installed == INSTALL_OK ? DOWNLOAD_OK : DOWNLOAD_INSTALL, FETCH_OK, installed};
}

const char* cart_install_result_text(CartInstallResult result) {
    switch (result) {
        case INSTALL_OK: return "installed";
        case INSTALL_NOT_A_CART: return "not a cart, or a damaged one";
        case INSTALL_OUTDATED: return "built for another firmware";
        case INSTALL_NO_SPACE: return "not enough free space";
        case INSTALL_DIRECTORY_FULL: return "the directory is full";
        case INSTALL_WRITE_FAILED: return "saving it failed";
    }
    abort();
}

const char* network_fetch_text(FetchResult result) {
    switch (result) {
        case FETCH_OK: return "ok";
        case FETCH_FAILED: return "the download failed";
        case FETCH_NOT_FOUND: return "not in the catalogue";
        case FETCH_TOO_LARGE: return "too large";
        case FETCH_NO_MEMORY: return "no memory for it";
    }
    abort();
}

const char* catalogue_download_text(DownloadStatus status) {
    switch (status.result) {
        case DOWNLOAD_OK: return "installed";
        case DOWNLOAD_FETCH: return network_fetch_text(status.fetch);
        case DOWNLOAD_DAMAGED: return "the download arrived damaged";
        case DOWNLOAD_INSTALL: return cart_install_result_text(status.install);
    }
    abort();
}
