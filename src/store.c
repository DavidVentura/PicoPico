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

// the game's installed cart with this id, if there is one
static const CartStoreEntry* installed_cart(const CartStoreEntry* entries, uint32_t count, const char* game, const char* id) {
    for (uint32_t i = 0; i < count; i++) {
        if (strncmp(entries[i].game, game, CART_ID_LEN) == 0 && strncmp(entries[i].id, id, CART_ID_LEN) == 0) return &entries[i];
    }
    return NULL;
}

InstalledState store_installed(const StoreGame* game) {
    uint32_t count;
    CartStoreEntry* entries = cart_store_list(&count);
    // the entry goes in last, so without it the game isn't there, whatever parts of it are
    InstalledState state = installed_cart(entries, count, game->id, game->id) != NULL ? INSTALLED_CURRENT : INSTALLED_NONE;
    for (uint8_t i = 0; state == INSTALLED_CURRENT && i < game->cart_count; i++) {
        const CartStoreEntry* cart = installed_cart(entries, count, game->id, game->carts[i].id);
        if (cart == NULL || cart->source_crc != game->carts[i].crc32) state = INSTALLED_OUTDATED;
    }
    free(entries);
    return state;
}

bool store_fits(const StoreGame* game) {
    CartPlacement* placements = malloc(MAX(game->cart_count, 1) * sizeof(CartPlacement));
    assert(placements != NULL);
    for (uint8_t i = 0; i < game->cart_count; i++) {
        placements[i] = (CartPlacement){game->carts[i].id, game->carts[i].size, game->carts[i].image_size};
    }
    bool fits = cart_store_fits(placements, game->cart_count);
    free(placements);
    return fits;
}

const char* store_install(const StoreGame* game, void (*progress)(uint32_t done, uint32_t total)) {
    DownloadStatus status = catalogue_install(game, progress);
    return status.result == DOWNLOAD_OK ? NULL : catalogue_download_text(status);
}

const char* store_remove(const char* game) {
    switch (cart_store_remove_game(game)) {
        case REMOVE_OK: return NULL;
        case REMOVE_NOT_FOUND: return "no such game";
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
