// The store on backends without a network: nothing to download, and no setup to do.
bool store_supported(void) {
    return false;
}

StoreState store_connect_begin(void) {
    return STORE_UNSUPPORTED;
}

StoreState store_connect_poll(void) {
    return STORE_UNSUPPORTED;
}

StoreIndex store_index(void) {
    return (StoreIndex){.state = STORE_UNSUPPORTED};
}

void store_index_free(StoreIndex* index) {
    *index = (StoreIndex){.state = STORE_UNSUPPORTED};
}

StorePage store_page(const char* link) {
    return (StorePage){.state = STORE_UNSUPPORTED};
}

void store_page_free(StorePage* page) {
    *page = (StorePage){.state = STORE_UNSUPPORTED};
}

InstalledState store_installed(const StoreGame* game) {
    abort();
}

// the store's screens only open where store_supported says there's a network
bool store_fits(const StoreGame* game) {
    abort();
}

const char* store_install(const StoreGame* game, void (*progress)(uint32_t done, uint32_t total)) {
    return "no network";
}

const char* store_remove(const char* game) {
    return "carts are built in";
}

StoreSpace store_space(void) {
    return (StoreSpace){0, 0};
}

const char* store_network_name(void) {
    return NULL;
}

// settings only offers setup where store_supported says there's a network
const char* store_setup_begin(void) {
    abort();
}

bool store_setup_saved(void) {
    return false;
}

void store_offline(void) {
}
