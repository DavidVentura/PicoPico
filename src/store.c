// The store: the catalogue over the console's network (network.h), installed where it keeps carts (cart_storage.h).
#define STORE_CONNECT_MS 20000

bool store_supported(void) {
    return true;
}

static StoreState store_network_state(NetworkState state) {
    switch (state) {
        case NETWORK_CONNECTING: return STORE_CONNECTING;
        case NETWORK_CONNECTED: return STORE_READY;
        case NETWORK_NO_CREDENTIALS: return STORE_NO_NETWORK;
        case NETWORK_NOT_FOUND: return STORE_NETWORK_NOT_FOUND;
        case NETWORK_WRONG_PASSWORD: return STORE_WRONG_PASSWORD;
        case NETWORK_NO_ADDRESS: return STORE_NO_ADDRESS;
        case NETWORK_FAILED: return STORE_UNREACHABLE;
        // joining ends setup, and a finished attempt turns the radio off
        case NETWORK_OFF:
        case NETWORK_SETUP: break;
    }
    abort();
}

StoreState store_connect_begin(void) {
    return store_network_state(network_connect_begin(STORE_CONNECT_MS));
}

StoreState store_connect_poll(void) {
    return store_network_state(network_connect_poll());
}

// the network can drop while browsing; joining again is the screens' to do, where it can be watched and cancelled
StoreIndex store_index(void) {
    if (network_status() != NETWORK_CONNECTED) return (StoreIndex){.state = STORE_UNREACHABLE};
    return catalogue_index();
}

void store_index_free(StoreIndex* index) {
    catalogue_index_free(index);
}

StorePage store_page(const char* link) {
    if (network_status() != NETWORK_CONNECTED) return (StorePage){.state = STORE_UNREACHABLE};
    return catalogue_page(link);
}

void store_page_free(StorePage* page) {
    catalogue_page_free(page);
}

InstalledState store_installed(const StoreCart* cart) {
    uint32_t count;
    CartStoreEntry* entries = cart_store_list(&count);
    InstalledState state = INSTALLED_NONE;
    for (uint32_t i = 0; i < count; i++) {
        if (strncmp(entries[i].id, cart->id, CART_ID_LEN) != 0) continue;
        state = entries[i].source_crc == cart->crc32 ? INSTALLED_CURRENT : INSTALLED_OUTDATED;
    }
    free(entries);
    return state;
}

bool store_fits(const StoreCart* cart) {
    return cart_store_fits(cart->size, cart->image_size);
}

const char* store_install(const StoreCart* cart, void (*progress)(uint32_t done, uint32_t total)) {
    DownloadStatus status = catalogue_install(cart, progress);
    return status.result == DOWNLOAD_OK ? NULL : catalogue_download_text(status);
}

const char* store_remove(const char* id) {
    switch (cart_store_remove(id)) {
        case REMOVE_OK: return NULL;
        case REMOVE_NOT_FOUND: return "no such cart";
        case REMOVE_WRITE_FAILED: return "removing it failed";
    }
    abort();
}

StoreSpace store_space(void) {
    uint32_t count;
    CartStoreEntry* entries = cart_store_list(&count);
    uint32_t used = 0;
    for (uint32_t i = 0; i < count; i++) used += entries[i].size;
    free(entries);
    return (StoreSpace){used, cart_store_capacity()};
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
