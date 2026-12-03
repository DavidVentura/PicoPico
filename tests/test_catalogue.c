#include <assert.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>
#include "src/main.c"

// A catalogue as scripts/serve_carts.py writes it, read by the console's catalogue reader and installed into a
// PC's cart store, which then lists the carts to run: everything the store screens do but the downloading.

void gfx_flip(void) {}
bool handle_input(void) { return false; }

static uint8_t* read_file(const char* dir, const char* name, uint32_t* size) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE* in = fopen(path, "rb");
    assert(in != NULL);
    fseek(in, 0, SEEK_END);
    *size = ftell(in);
    fseek(in, 0, SEEK_SET);
    uint8_t* data = malloc(*size);
    assert(data != NULL && fread(data, 1, *size, in) == *size);
    fclose(in);
    return data;
}

static StorePage read_page(const char* dir, const char* link) {
    uint32_t size;
    uint8_t* data = read_file(dir, link, &size);
    StorePage page = catalogue_page_read(data, size);
    free(data);
    return page;
}

static StoreState join(void) {
    StoreState state = store_connect_begin();
    // the test backend's clock only moves with delay()
    while (state == STORE_CONNECTING) {
        delay(50);
        state = store_connect_poll();
    }
    return state;
}

static uint32_t progress_total;

static void progress(uint32_t got, uint32_t total) {
    assert(got <= total);
    progress_total = total;
}

static bool cart_listed(const char* id) {
    assert(cart_catalogue_init());
    for (uint16_t i = 0; i < cart_count(); i++) {
        if (strcmp(cart_at(i)->id, id) == 0) return cart_at(i)->runnable;
    }
    return false;
}

int main(void) {
    char store[] = "/tmp/picopico-store-XXXXXX";
    assert(mkdtemp(store) != NULL);
    setenv("PICOPICO_STORE", store, 1);
    char dir[512];
    snprintf(dir, sizeof(dir), "%s/%08x", CATALOGUE_EXPORT, cart_abi);

    uint32_t size;
    uint8_t* data = read_file(dir, "index.bin", &size);
    StoreIndex index = catalogue_index_read(data, size);
    assert(index.state == STORE_READY && index.count > 0 && index.letter_count > 0);
    // an index cut short is refused, not read as far as it goes
    assert(catalogue_index_read(data, size - 1).state == STORE_FAILED);
    free(data);

    // every cart once, in name order, over the pages' links
    uint16_t seen = 0;
    char link[STORE_LINK_MAX + 1], previous[STORE_NAME_MAX + 1] = "";
    snprintf(link, sizeof(link), "%s", index.first);
    while (link[0]) {
        StorePage page = read_page(dir, link);
        assert(page.state == STORE_READY && page.count > 0);
        for (uint8_t i = 0; i < page.count; i++) {
            StoreCart* cart = &page.carts[i];
            assert(strcasecmp(previous, cart->name) <= 0);
            snprintf(previous, sizeof(previous), "%s", cart->name);
            assert(store_installed(cart) == INSTALLED_NONE && store_fits(cart));
            char name[CART_ID_LEN + 8];
            snprintf(name, sizeof(name), "%s.cart", cart->id);
            uint8_t* file = read_file(dir, name, &size);
            // a byte changed on the way is caught before anything is installed
            file[size / 2] ^= 1;
            assert(catalogue_install_file(cart, file, size).result == DOWNLOAD_DAMAGED);
            file[size / 2] ^= 1;
            assert(catalogue_install_file(cart, file, size).result == DOWNLOAD_OK);
            free(file);
            assert(store_installed(cart) == INSTALLED_CURRENT && cart_listed(cart->id));
            seen++;
        }
        snprintf(link, sizeof(link), "%s", page.next);
        store_page_free(&page);
    }
    assert(seen == index.count);
    // each letter's page has a cart starting with it
    for (uint8_t i = 0; i < index.letter_count; i++) {
        StorePage page = read_page(dir, index.letters[i].page);
        bool found = false;
        for (uint8_t k = 0; k < page.count; k++) found |= tolower(page.carts[k].name[0]) == tolower(index.letters[i].letter);
        assert(found);
        store_page_free(&page);
    }

    // joining fails as the network says, and works when it does
    setenv("PICOPICO_WIFI", "wrong-password", 1);
    assert(join() == STORE_WRONG_PASSWORD && network_status() == NETWORK_OFF);
    setenv("PICOPICO_WIFI", "none", 1);
    assert(store_connect_begin() == STORE_NO_NETWORK);
    setenv("PICOPICO_WIFI", "ok", 1);
    assert(join() == STORE_READY);

    // the same catalogue from scripts/serve_carts.py, downloaded and installed over HTTP
    char port[8], url[64];
    snprintf(port, sizeof(port), "%d", 20000 + getpid() % 20000);
    snprintf(url, sizeof(url), "http://127.0.0.1:%s", port);
    setenv("PICOPICO_CATALOGUE", url, 1);
    setenv("PICOPICO_NET_KBPS", "0", 1);
    pid_t server = fork();
    if (server == 0) {
        execlp("python3", "python3", SERVE_CARTS, "--build", CATALOGUE_BUILD, "--port", port, (char*)NULL);
        _exit(127);
    }
    StoreIndex served = {.state = STORE_NO_SERVER};
    for (uint16_t tries = 0; served.state == STORE_NO_SERVER && tries < 100; tries++) {
        usleep(100 * 1000);
        served = store_index();
    }
    assert(served.state == STORE_READY && served.count == index.count);
    StorePage page = store_page(served.first);
    assert(page.state == STORE_READY);
    StoreCart* downloaded = &page.carts[0];
    assert(store_remove(downloaded->id) == NULL && store_installed(downloaded) == INSTALLED_NONE);
    assert(store_install(downloaded, progress) == NULL);
    assert(progress_total == downloaded->size && store_installed(downloaded) == INSTALLED_CURRENT);
    assert(cart_listed(downloaded->id));
    store_page_free(&page);
    store_index_free(&served);
    kill(server, SIGTERM);
    waitpid(server, NULL, 0);
    store_offline();

    // a store too full for one more: the cart says so before it's downloaded, and installing it is refused
    StorePage first = read_page(dir, index.first);
    StoreCart* cart = &first.carts[0];
    assert(store_remove(cart->id) == NULL && !cart_listed(cart->id) && store_installed(cart) == INSTALLED_NONE);
    char kb[16];
    snprintf(kb, sizeof(kb), "%u", store_space().used / 1024 + cart->size / 1024 / 2);
    setenv("PICOPICO_STORE_KB", kb, 1);
    assert(!store_fits(cart));
    char name[CART_ID_LEN + 8];
    snprintf(name, sizeof(name), "%s.cart", cart->id);
    uint8_t* file = read_file(dir, name, &size);
    DownloadStatus refused = catalogue_install_file(cart, file, size);
    assert(refused.result == DOWNLOAD_INSTALL && refused.install == INSTALL_NO_SPACE);
    free(file);
    store_page_free(&first);
    store_index_free(&index);
    printf("ok: %u carts\n", seen);
    return 0;
}
