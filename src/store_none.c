// The store on backends without a network: nothing to download, and no setup to do.
bool store_supported(void) {
    return false;
}

StoreCatalogue store_catalogue(void) {
    return (StoreCatalogue){STORE_UNSUPPORTED, NULL, 0};
}

void store_catalogue_free(StoreCatalogue* catalogue) {
    *catalogue = (StoreCatalogue){STORE_UNSUPPORTED, NULL, 0};
}

bool store_label(const StoreCart* cart, uint8_t packed[8192]) {
    return false;
}

bool store_installed_current(const StoreCart* cart) {
    return false;
}

const char* store_install(const StoreCart* cart, void (*progress)(uint32_t done, uint32_t total)) {
    return "no network";
}

const char* store_remove(const char* id) {
    return "carts are built in";
}

StoreSpace store_space(void) {
    return (StoreSpace){0, 0};
}

const char* store_network_name(void) {
    return NULL;
}

const char* store_setup_begin(void) {
    return NULL;
}

bool store_setup_saved(void) {
    return false;
}

void store_offline(void) {
}
