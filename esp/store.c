// The store on the console: the catalogue over Wi-Fi, installed into the carts partition.
#include "miniz.h"

#define STORE_CONNECT_MS 20000
#define STORE_LABEL_LIMIT (16 * 1024)

bool store_supported(void) {
    return true;
}

StoreCatalogue store_catalogue(void) {
    NetworkState network = network_connect(STORE_CONNECT_MS);
    if (network == NETWORK_NO_CREDENTIALS) return (StoreCatalogue){STORE_NO_NETWORK, NULL, 0};
    if (network != NETWORK_CONNECTED) return (StoreCatalogue){STORE_UNREACHABLE, NULL, 0};
    Catalogue catalogue;
    CatalogueStatus status = catalogue_fetch(&catalogue);
    if (status.result == CATALOGUE_NO_URL) return (StoreCatalogue){STORE_NO_CATALOGUE, NULL, 0};
    if (status.result != CATALOGUE_OK) return (StoreCatalogue){STORE_FAILED, NULL, 0};
    return (StoreCatalogue){STORE_READY, catalogue.carts, catalogue.count};
}

void store_catalogue_free(StoreCatalogue* catalogue) {
    free(catalogue->carts);
    *catalogue = (StoreCatalogue){STORE_FAILED, NULL, 0};
}

bool store_label(const StoreCart* cart, uint8_t packed[8192]) {
    if (!cart->has_label) return false;
    char file[STORE_ID_MAX + 8];
    snprintf(file, sizeof(file), "%s.label", cart->id);
    char url[CATALOGUE_URL_MAX + 64];
    if (!catalogue_url(url, sizeof(url), file)) return false;
    HttpBody body;
    if (network_fetch(url, STORE_LABEL_LIMIT, &body, NULL) != FETCH_OK) return false;
    tinfl_decompressor* inflater = heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM);
    assert(inflater != NULL);
    tinfl_init(inflater);
    size_t in = body.size, out = 8192;
    tinfl_status status = tinfl_decompress(inflater, body.data, &in, packed, packed, &out,
                                           TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    free(inflater);
    free(body.data);
    return status == TINFL_STATUS_DONE && out == 8192;
}

bool store_installed_current(const StoreCart* cart) {
    uint32_t count;
    cart_dir_entry* entries = cart_store_entries(&count);
    bool current = false;
    for (uint32_t i = 0; i < count; i++) {
        if (strncmp(entries[i].id, cart->id, CART_ID_LEN) == 0) current = entries[i].source_crc == cart->crc32;
    }
    free(entries);
    return current;
}

const char* store_install(const StoreCart* cart, void (*progress)(uint32_t done, uint32_t total)) {
    DownloadStatus status = catalogue_install(cart, progress);
    return status.result == DOWNLOAD_OK ? NULL : catalogue_download_text(status);
}

const char* store_remove(const char* id) {
    switch (cart_store_remove(id)) {
        case REMOVE_OK: return NULL;
        case REMOVE_NOT_FOUND: return "no such cart";
        case REMOVE_FLASH_FAILED: return "writing flash failed";
    }
    abort();
}

StoreSpace store_space(void) {
    uint32_t count;
    cart_dir_entry* entries = cart_store_entries(&count);
    uint32_t used = 0;
    for (uint32_t i = 0; i < count; i++) used += entries[i].size;
    free(entries);
    return (StoreSpace){used, cart_store_partition()->size};
}

const char* store_network_name(void) {
    static WifiCredentials credentials;
    return network_credentials(&credentials) ? credentials.ssid : NULL;
}

const char* store_setup_begin(void) {
    network_setup_begin();
    return network_setup_name();
}

bool store_setup_saved(void) {
    return network_setup_saved();
}

void store_offline(void) {
    network_disconnect();
}
