// The store on the console: the catalogue over Wi-Fi, installed into the carts partition.
#define STORE_CONNECT_MS 20000

bool store_supported(void) {
    return true;
}

StoreIndex store_index(void) {
    NetworkState network = network_connect(STORE_CONNECT_MS);
    if (network == NETWORK_NO_CREDENTIALS) return (StoreIndex){.state = STORE_NO_NETWORK};
    if (network != NETWORK_CONNECTED) return (StoreIndex){.state = STORE_UNREACHABLE};
    return catalogue_index();
}

void store_index_free(StoreIndex* index) {
    catalogue_index_free(index);
}

StorePage store_page(const char* link) {
    if (network_connect(STORE_CONNECT_MS) != NETWORK_CONNECTED) return (StorePage){.state = STORE_UNREACHABLE};
    return catalogue_page(link);
}

void store_page_free(StorePage* page) {
    catalogue_page_free(page);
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
