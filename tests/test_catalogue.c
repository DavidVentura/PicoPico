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
// PC's cart store, which then lists the games to run: everything the store screens do but the downloading. Some
// games are several carts (tests/carts/mc/mc_title.p8), which go in whole or not at all.

void gfx_flip(void) {}
InputRead handle_input(void) { return (InputRead){.quit = false}; }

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

static uint32_t progress_done, progress_total;

static void progress(uint32_t done, uint32_t total) {
    assert(done <= total);
    progress_done = done;
    progress_total = total;
}

// the catalogue's directory, which test downloads come from
static char export_dir[512];
// the cart whose download arrives with a byte changed, if any
static const char* damaged_cart;

static FetchResult fetch_exported(const StoreCart* cart, HttpBody* body, void (*report)(uint32_t got, uint32_t total)) {
    char name[CART_ID_LEN + 8];
    snprintf(name, sizeof(name), "%s.cart", cart->id);
    body->data = read_file(export_dir, name, &body->size);
    if (damaged_cart != NULL && strcmp(cart->id, damaged_cart) == 0) body->data[body->size / 2] ^= 1;
    if (report != NULL) report(body->size, body->size);
    return FETCH_OK;
}

static bool cart_listed(const char* id) {
    assert(cart_catalogue_init());
    for (uint16_t i = 0; i < cart_count(); i++) {
        if (strcmp(cart_at(i)->id, id) == 0) return cart_at(i)->runnable;
    }
    return false;
}

// an installed cart as the menu has it
static const GameCart* listed_cart_by_id(const char* id) {
    assert(cart_catalogue_init());
    for (uint16_t i = 0; i < cart_count(); i++) {
        if (strcmp(cart_at(i)->id, id) == 0) return cart_at(i);
    }
    abort();
}

// how many of the game's carts the store holds as the game's
static uint8_t carts_stored(const char* game) {
    uint32_t count;
    CartStoreEntry* entries = cart_store_list(&count);
    uint8_t found = 0;
    for (uint32_t i = 0; i < count; i++) found += strcmp(entries[i].game, game) == 0;
    free(entries);
    return found;
}

// whether the menu lists the game, by its entry; it lists nothing else, and nothing twice
static bool menu_lists(const char* game) {
    assert(cart_catalogue_init());
    CartList list = cart_list();
    bool found = false;
    for (uint16_t i = 0; i < list.count; i++) {
        const GameCart* cart = cart_at(list.order[i]);
        assert(strcmp(cart->id, cart->game) == 0);
        if (strcmp(cart->id, game) == 0) {
            assert(!found);
            found = true;
        }
    }
    cart_list_free(&list);
    return found;
}

// A failed cart takes the game's carts installed before it out again, and the game isn't listed; one that fails
// before anything went in leaves the store as it was.
static void install_rolls_back(const StoreGame* game) {
    uint32_t before_count;
    free(cart_store_list(&before_count));
    for (uint8_t failing = 0; failing < game->cart_count; failing++) {
        damaged_cart = game->carts[failing].id;
        DownloadStatus status = catalogue_install_game(game, fetch_exported, NULL);
        assert(status.result == DOWNLOAD_DAMAGED);
        assert(carts_stored(game->id) == 0 && store_installed(game) == INSTALLED_NONE && !menu_lists(game->id));
        uint32_t count;
        free(cart_store_list(&count));
        assert(count == before_count);
    }
    damaged_cart = NULL;
}

// a page of one game as serve_carts.py writes it, made by hand to be wrong in one way at a time
typedef struct {
    const char* id;
    uint32_t size, image_size;
} PageCart;

static uint32_t put(uint8_t* at, uint32_t value, uint8_t width) {
    for (uint8_t i = 0; i < width; i++) at[i] = value >> (8 * i);
    return width;
}

static uint32_t put_field(uint8_t* at, const char* text) {
    memset(at, 0, CATALOGUE_FIELD_LEN);
    memcpy(at, text, strlen(text));
    return CATALOGUE_FIELD_LEN;
}

static StoreState page_state(const char* magic, const char* game, uint32_t size, const PageCart* carts, uint8_t count) {
    uint8_t page[1024];
    uint32_t at = 0;
    memcpy(page, magic, 4);
    at += 4;
    at += put(page + at, 0, 1);
    at += put(page + at, 0, 1);
    at += put(page + at, 1, 1);
    at += put_field(page + at, game);
    at += put_field(page + at, "a game");
    at += put_field(page + at, "by someone");
    at += put_field(page + at, "1.2");
    at += put(page + at, size, 4);
    at += put(page + at, 0, 2);
    at += put(page + at, count, 1);
    for (uint8_t i = 0; i < count; i++) {
        at += put_field(page + at, carts[i].id);
        at += put(page + at, carts[i].size, 4);
        at += put(page + at, carts[i].image_size, 4);
        at += put(page + at, 0x12345678, 4);
    }
    StorePage read = catalogue_page_read(page, at);
    StoreState state = read.state;
    if (state == STORE_READY) {
        assert(read.count == 1 && read.games[0].cart_count == count && strcmp(read.games[0].id, game) == 0);
        assert(strcmp(read.games[0].author, "by someone") == 0 && strcmp(read.games[0].version, "1.2") == 0);
        store_page_free(&read);
    }
    // cut short anywhere, it's refused
    for (uint32_t cut = 0; state == STORE_READY && cut < at; cut++) assert(catalogue_page_read(page, cut).state == STORE_FAILED);
    return state;
}

static void pages_that_dont_read(void) {
    PageCart whole[] = {{"part", 100, 80}, {"game", 50, 40}};
    assert(page_state("PCP5", "game", 150, whole, 2) == STORE_READY);
    // a page of a format before this one
    assert(page_state("PCP2", "game", 150, whole, 2) == STORE_FAILED);
    assert(page_state("PCP4", "game", 150, whole, 2) == STORE_FAILED);
    // sizes that don't add up to the game's
    assert(page_state("PCP5", "game", 151, whole, 2) == STORE_FAILED);
    // the entry, which goes in last, isn't last
    PageCart entry_first[] = {{"game", 50, 40}, {"part", 100, 80}};
    assert(page_state("PCP5", "game", 150, entry_first, 2) == STORE_FAILED);
    // no carts, a cart twice, a cart mapping more than its file
    assert(page_state("PCP5", "game", 0, NULL, 0) == STORE_FAILED);
    PageCart twice[] = {{"game", 50, 40}, {"game", 50, 40}};
    assert(page_state("PCP5", "game", 100, twice, 2) == STORE_FAILED);
    PageCart too_big[] = {{"game", 50, 60}};
    assert(page_state("PCP5", "game", 50, too_big, 1) == STORE_FAILED);
}

int main(void) {
    char store[] = "/tmp/picopico-store-XXXXXX";
    assert(mkdtemp(store) != NULL);
    setenv("PICOPICO_STORE", store, 1);
    snprintf(export_dir, sizeof(export_dir), "%s/%08x", CATALOGUE_EXPORT, cart_abi);
    const char* dir = export_dir;
    pages_that_dont_read();

    uint32_t size;
    uint8_t* data = read_file(dir, "index.bin", &size);
    StoreIndex index = catalogue_index_read(data, size);
    assert(index.state == STORE_READY && index.count > 0);
    // an index cut short is refused, not read as far as it goes
    assert(catalogue_index_read(data, size - 1).state == STORE_FAILED);
    free(data);

    // every game once, in name order, over the pages' links
    uint16_t seen = 0, several = 0, named = 0;
    uint32_t carts = 0;
    char link[STORE_LINK_MAX + 1], previous[STORE_NAME_MAX + 1] = "";
    snprintf(link, sizeof(link), "%s", index.first);
    while (link[0]) {
        StorePage page = read_page(dir, link);
        assert(page.state == STORE_READY && page.count > 0);
        for (uint8_t i = 0; i < page.count; i++) {
            StoreGame* game = &page.games[i];
            assert(strcasecmp(previous, game->name) <= 0);
            snprintf(previous, sizeof(previous), "%s", game->name);
            assert(store_installed(game) == INSTALLED_NONE && store_fits(game));
            install_rolls_back(game);
            assert(catalogue_install_game(game, fetch_exported, progress).result == DOWNLOAD_OK);
            // the progress is the whole game's
            assert(progress_done == game->size && progress_total == game->size);
            assert(store_installed(game) == INSTALLED_CURRENT && cart_listed(game->id) && menu_lists(game->id));
            assert(carts_stored(game->id) == game->cart_count);
            // shown the same once it's in: the label's title and author, the code's first two lines' comments, or its
            // id without a title
            const GameCart* listed = listed_cart_by_id(game->id);
            assert(strcmp(listed->name, game->name) == 0 && strcmp(listed->author, game->author) == 0 &&
                   strcmp(listed->version, game->version) == 0);
            named += strcmp(game->id, "celeste") == 0 && strcmp(game->name, "~celeste~") == 0 &&
                     strcmp(game->author, "matt thorson + noel berry") == 0 && game->version[0] == 0;
            named += strcmp(game->id, "hello_world") == 0 && strcmp(game->name, "hello_world") == 0 &&
                     game->author[0] == 0;
            // the parts are there for load(), but the menu lists the game once
            for (uint8_t k = 0; k + 1 < game->cart_count; k++) {
                assert(cart_listed(game->carts[k].id) && !menu_lists(game->carts[k].id));
            }
            several += game->cart_count > 1;
            carts += game->cart_count;
            seen++;
        }
        snprintf(link, sizeof(link), "%s", page.next);
        store_page_free(&page);
    }
    assert(seen == index.count && several > 0 && named == 2);
    assert(cart_catalogue_init() && cart_count() == carts);

    // the menu lists carts from the store's index alone, so what goes in is checked whole: a cart file cut short, one
    // whose listing reaches past its image, and one whose name doesn't end are refused
    uint32_t celeste_size;
    uint8_t* celeste = read_file(PICOPICO_STORE_DIR, "celeste.cart", &celeste_size);
    assert(cart_store_add("celeste", "celeste", celeste, celeste_size / 2) == INSTALL_NOT_A_CART);
    CartListing* listing = (CartListing*)(celeste + sizeof(CartLoadedHeader));
    uint32_t label_at = listing->section_offset[CART_LABEL];
    listing->section_offset[CART_LABEL] = celeste_size;
    assert(cart_store_add("celeste", "celeste", celeste, celeste_size) == INSTALL_NOT_A_CART);
    listing->section_offset[CART_LABEL] = label_at;
    memset(listing->name, 'x', sizeof(listing->name));
    assert(cart_store_add("celeste", "celeste", celeste, celeste_size) == INSTALL_NOT_A_CART);
    free(celeste);
    assert(cart_listed("celeste") && cart_count() == carts);

    // a game asked for by a host starts from its entry, found by the game's exact id; a part's id is no game's
    StorePage first = read_page(dir, index.first);

    // the menu finds its game again by id when the list changes under it: a game listed before it going and coming
    // back moves it up and down
    CartList list = cart_list();
    uint16_t at = list.count - 1;
    GameId kept = game_id_of(listed_cart(&list, at));
    cart_list_free(&list);
    assert(store_remove(first.games[0].id) == NULL);
    assert(cart_catalogue_init());
    list = cart_list();
    assert(cart_list_find(&list, kept) == at - 1 && strcmp(listed_cart(&list, at - 1)->id, kept.id) == 0);
    cart_list_free(&list);
    assert(catalogue_install_game(&first.games[0], fetch_exported, NULL).result == DOWNLOAD_OK);
    assert(cart_catalogue_init());
    list = cart_list();
    assert(cart_list_find(&list, kept) == at);
    // a game gone from the list opens it at the top
    assert(cart_list_find(&list, (GameId){"no_such_game"}) == 0);
    cart_list_free(&list);
    const StoreGame* game = NULL;
    for (uint8_t i = 0; i < first.count; i++) {
        if (first.games[i].cart_count > 1) game = &first.games[i];
    }
    assert(game != NULL);
    assert(handoff_request(game->id) == REQUEST_TAKEN);
    const GameCart* started = handoff_take_request();
    assert(started != NULL && strcmp(started->id, game->id) == 0);
    assert(handoff_request(game->carts[0].id) == REQUEST_TAKEN && handoff_take_request() == NULL);

    // a part that doesn't go in for want of room takes the parts before it out again
    assert(store_remove(game->id) == NULL && carts_stored(game->id) == 0 && store_installed(game) == INSTALLED_NONE);
    const StoreCart* entry = &game->carts[game->cart_count - 1];
    char kb[16];
    snprintf(kb, sizeof(kb), "%u", (store_space().used + game->size - entry->size / 2) / 1024);
    setenv("PICOPICO_STORE_KB", kb, 1);
    assert(!store_fits(game));
    DownloadStatus refused = catalogue_install_game(game, fetch_exported, NULL);
    assert(refused.result == DOWNLOAD_INSTALL && refused.install == INSTALL_NO_SPACE);
    assert(carts_stored(game->id) == 0 && store_installed(game) == INSTALLED_NONE);
    unsetenv("PICOPICO_STORE_KB");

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
    for (uint8_t i = 0; i < page.count; i++) {
        StoreGame* downloaded = &page.games[i];
        // all but the game that didn't fit above are still installed
        if (strcmp(downloaded->id, game->id) != 0) assert(store_remove(downloaded->id) == NULL);
        assert(store_installed(downloaded) == INSTALLED_NONE);
        assert(store_install(downloaded, progress) == NULL);
        assert(progress_done == downloaded->size && progress_total == downloaded->size);
        assert(store_installed(downloaded) == INSTALLED_CURRENT && menu_lists(downloaded->id));
    }
    store_page_free(&page);
    kill(server, SIGTERM);
    waitpid(server, NULL, 0);
    store_offline();

    // a store too full for one more: the game says so before it's downloaded, and installing it is refused
    const StoreGame* single = NULL;
    for (uint8_t i = 0; i < first.count && single == NULL; i++) {
        if (first.games[i].cart_count == 1) single = &first.games[i];
    }
    assert(single != NULL);
    assert(store_remove(single->id) == NULL && !cart_listed(single->id) && store_installed(single) == INSTALLED_NONE);
    snprintf(kb, sizeof(kb), "%u", store_space().used / 1024 + single->size / 1024 / 2);
    setenv("PICOPICO_STORE_KB", kb, 1);
    assert(!store_fits(single));
    char name[CART_ID_LEN + 8];
    snprintf(name, sizeof(name), "%s.cart", single->carts[0].id);
    uint8_t* file = read_file(dir, name, &size);
    refused = catalogue_install_file(&single->carts[0], single->id, file, size);
    assert(refused.result == DOWNLOAD_INSTALL && refused.install == INSTALL_NO_SPACE);
    free(file);
    unsetenv("PICOPICO_STORE_KB");

    store_page_free(&first);
    printf("ok: %u games, %u of several carts\n", seen, several);
    return 0;
}
