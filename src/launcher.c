// The console's own menu: the carts to play, under settings for the network, downloading carts and the space they
// take. O picks, X goes back, and the pause button opens a cart's options (update, delete).

#define LAUNCHER_VISIBLE 3
#define LAUNCHER_LINE_MAX 32

typedef struct {
    char text[LAUNCHER_LINE_MAX + 1];
    uint8_t color;
} LauncherLine;

static bool pressed(uint8_t button) {
    return buttons_frame[button];
}

// each screen starts without the press that opened it, which is still in buttons_frame until the next frame
static void launcher_enter(void) {
    input_ignore_held();
}

// a frame of the console's own screens; the pause button means nothing to the pause menu here
static void launcher_frame(void) {
    static uint32_t frames;
    // the bar above the screen shows the clock and the radio, which the network screens turn on and off
    if (frames++ % 30 == 0) drawHud();
    frame_present();
}

static void launcher_text(const char* text, int16_t x, int16_t y, uint8_t color) {
    _print(text, strlen(text), x, y, color);
}

// a box of lines in the middle of the screen, with a marker at the selected one (-1 for none)
static void launcher_box(const LauncherLine* lines, uint8_t count, int8_t selected) {
    uint8_t longest = 0;
    for (uint8_t i = 0; i < count; i++) longest = MAX(longest, strlen(lines[i].text));
    const int16_t width = 4 * longest + 16, height = 8 * count + 6;
    const int16_t x0 = (SCREEN_WIDTH - width) / 2, y0 = (SCREEN_HEIGHT - height) / 2;
    gfx_rectfill(x0, y0, x0 + width - 1, y0 + height - 1, 0);
    gfx_rect(x0 + 1, y0 + 1, x0 + width - 2, y0 + height - 2, 7);
    for (uint8_t i = 0; i < count; i++) {
        int16_t y = y0 + 4 + 8 * i;
        // P8SCII 0x17 is the right-pointing triangle
        if (i == selected) _print("\x17", 1, x0 + 4, y, 7);
        launcher_text(lines[i].text, x0 + 12, y, lines[i].color);
    }
}

// a message until O or X
static void launcher_message(const char* first, const char* second) {
    launcher_enter();
    LauncherLine lines[2] = {{.color = 7}, {.color = 6}};
    snprintf(lines[0].text, sizeof(lines[0].text), "%s", first);
    snprintf(lines[1].text, sizeof(lines[1].text), "%s", second ? second : "");
    do {
        gfx_cls(0);
        launcher_box(lines, second ? 2 : 1, -1);
        launcher_frame();
    } while (!wants_to_quit && !pressed(BTN_IDX_A) && !pressed(BTN_IDX_B));
}

// a single frame saying what the console is busy with, shown before something that blocks
static void launcher_busy(const char* doing) {
    LauncherLine line = {.color = 7};
    snprintf(line.text, sizeof(line.text), "%s", doing);
    gfx_cls(0);
    launcher_box(&line, 1, -1);
    launcher_frame();
}

static void launcher_progress(uint32_t done, uint32_t total) {
    static uint32_t drawn;
    // a frame per 4KB is plenty, and the download isn't held up waiting on the screen
    if (done < total && done - drawn < 4096 && done > drawn) return;
    drawn = done;
    char text[24];
    snprintf(text, sizeof(text), "%lu / %lu KB", (unsigned long)(done >> 10), (unsigned long)(total >> 10));
    gfx_cls(0);
    launcher_text("downloading", 40, 50, 7);
    gfx_rect(14, 60, 113, 67, 7);
    gfx_rectfill(16, 62, 16 + (int32_t)96 * done / MAX(total, 1) - 1, 65, 11);
    launcher_text(text, 64 - 2 * strlen(text), 72, 6);
    launcher_frame();
}

// a label in the menu's picture area, two pixels to a byte; NULL for a cart without one, shown dark blue
static void launcher_label(const uint8_t* packed) {
    if (packed == NULL) {
        memset(graphics.label.sprite_data, 1, sizeof(graphics.label.sprite_data));
    } else {
        memcpy(graphics.label.sprite_data, packed, sizeof(graphics.label.sprite_data) / 2);
        unpack_pixels_in_place(graphics.label.sprite_data, sizeof(graphics.label.sprite_data) / 2);
    }
    render_stretched(&graphics.label, 0, 0, 127, 127, 16, 0, 96, 96, false, false);
}

static const char* store_state_text(StoreState state) {
    switch (state) {
        case STORE_READY: return "ready";
        case STORE_UNSUPPORTED: return "no network on this console";
        case STORE_NO_NETWORK: return "set up wi-fi first";
        case STORE_UNREACHABLE: return "can't reach the network";
        case STORE_NO_CATALOGUE: return "no catalogue set";
        case STORE_NO_SERVER: return "can't reach the catalogue";
        case STORE_NOT_SERVED: return "no carts for this firmware";
        case STORE_FAILED: return "can't read the catalogue";
    }
    abort();
}

// ---- network setup ----

static void launcher_setup(void) {
    launcher_enter();
    // starting the access point and scanning for the networks to offer takes a few seconds
    launcher_busy("starting wi-fi setup...");
    const char* network = store_setup_begin();
    LauncherLine lines[4] = {{"on your phone, join", 6}, {"", 7}, {"and open", 6}, {"192.168.4.1", 7}};
    snprintf(lines[1].text, sizeof(lines[1].text), "%s", network);
    while (!wants_to_quit && !pressed(BTN_IDX_B) && !store_setup_saved()) {
        gfx_cls(0);
        launcher_box(lines, 4, -1);
        launcher_text("x: cancel", 46, 112, 5);
        launcher_frame();
    }
    bool saved = store_setup_saved();
    store_offline();
    if (saved) launcher_message("wi-fi saved", store_network_name());
}

// ---- downloading carts ----

typedef enum { INSTALLED_NONE, INSTALLED_CURRENT, INSTALLED_OUTDATED } InstalledState;

static InstalledState launcher_installed(const StoreCart* cart) {
    for (uint16_t i = 0; i < cart_count(); i++) {
        if (strcmp(cart_at(i)->id, cart->id) != 0) continue;
        return store_installed_current(cart) ? INSTALLED_CURRENT : INSTALLED_OUTDATED;
    }
    return INSTALLED_NONE;
}

// a catalogue cover in the menu's picture area, as packed at its size; NULL for a cart without a label, shown dark blue
static void launcher_cover(const uint8_t* packed) {
    const int16_t x0 = (SCREEN_WIDTH - STORE_COVER_SIZE) / 2;
    if (packed == NULL) {
        gfx_rectfill(x0, 0, x0 + STORE_COVER_SIZE - 1, STORE_COVER_SIZE - 1, 1);
        return;
    }
    for (int16_t y = 0; y < STORE_COVER_SIZE; y++) {
        for (int16_t x = 0; x < STORE_COVER_SIZE; x++) {
            uint8_t pair = packed[(y * STORE_COVER_SIZE + x) / 2];
            put_pixel(x0 + x, y, x & 1 ? pair >> 4 : pair & 0x0f);
        }
    }
}

// The pages browsed so far, as fetched by their links: the one shown and its neighbours, so scrolling across a
// page's edge doesn't wait on the network.
#define STORE_CACHED_PAGES 3
typedef struct {
    char link[STORE_LINK_MAX + 1];
    StorePage page;
    InstalledState* installed;
    uint32_t used;
} CachedPage;

typedef struct {
    CachedPage slots[STORE_CACHED_PAGES];
    uint32_t clock;
} PageCache;

static void page_cache_free(PageCache* cache) {
    for (uint8_t i = 0; i < STORE_CACHED_PAGES; i++) {
        if (cache->slots[i].link[0] == 0) continue;
        store_page_free(&cache->slots[i].page);
        free(cache->slots[i].installed);
        cache->slots[i] = (CachedPage){0};
    }
}

static CachedPage* page_find(PageCache* cache, const char* link) {
    for (uint8_t i = 0; i < STORE_CACHED_PAGES; i++) {
        if (cache->slots[i].link[0] && strcmp(cache->slots[i].link, link) == 0) return &cache->slots[i];
    }
    return NULL;
}

// the page behind a link, fetched into the least recently used slot when it isn't cached; NULL when it can't be read
static CachedPage* page_load(PageCache* cache, const char* link) {
    CachedPage* cached = page_find(cache, link);
    if (cached != NULL) {
        cached->used = ++cache->clock;
        return cached;
    }
    StorePage page = store_page(link);
    if (page.state != STORE_READY || page.count == 0) {
        if (page.state == STORE_READY) store_page_free(&page);
        return NULL;
    }
    CachedPage* oldest = &cache->slots[0];
    for (uint8_t i = 1; i < STORE_CACHED_PAGES; i++) {
        if (cache->slots[i].used < oldest->used) oldest = &cache->slots[i];
    }
    if (oldest->link[0]) {
        store_page_free(&oldest->page);
        free(oldest->installed);
    }
    *oldest = (CachedPage){.page = page, .used = ++cache->clock};
    snprintf(oldest->link, sizeof(oldest->link), "%s", link);
    oldest->installed = malloc(page.count * sizeof(InstalledState));
    assert(oldest->installed != NULL);
    for (uint8_t i = 0; i < page.count; i++) oldest->installed[i] = launcher_installed(&page.carts[i]);
    return oldest;
}

static char lowered(char c) {
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

// where a letter jump lands on the page the index gives: the first cart there with the letter
static uint8_t letter_start(const StorePage* page, char letter) {
    for (uint8_t i = 0; i < page->count; i++) {
        if (lowered(page->carts[i].name[0]) == letter) return i;
    }
    return 0;
}

static void launcher_store(void) {
    launcher_enter();
    launcher_busy("connecting...");
    StoreIndex index = store_index();
    if (index.state != STORE_READY) {
        launcher_message(store_state_text(index.state), NULL);
        return;
    }
    if (index.count == 0) {
        store_index_free(&index);
        launcher_message("the catalogue is empty", NULL);
        return;
    }
    PageCache cache = {0};
    CachedPage* shown = page_load(&cache, index.first);
    if (shown == NULL) {
        store_index_free(&index);
        launcher_message("can't read the catalogue", NULL);
        return;
    }
    uint8_t pos = 0;
    while (!wants_to_quit && !pressed(BTN_IDX_B)) {
        CachedPage* moved = NULL;
        uint8_t moved_pos = 0;
        if (pressed(BTN_IDX_DOWN)) {
            if (pos + 1 < shown->page.count) pos++;
            else if (shown->page.next[0]) moved = page_load(&cache, shown->page.next);
        }
        if (pressed(BTN_IDX_UP)) {
            if (pos > 0) pos--;
            else if (shown->page.prev[0] && (moved = page_load(&cache, shown->page.prev)) != NULL) moved_pos = moved->page.count - 1;
        }
        if (pressed(BTN_IDX_LEFT) || pressed(BTN_IDX_RIGHT)) {
            char current = lowered(shown->page.carts[pos].name[0]);
            const StoreLetter* target = NULL;
            for (uint8_t i = 0; i < index.letter_count; i++) {
                char letter = lowered(index.letters[i].letter);
                if (pressed(BTN_IDX_RIGHT) && letter > current) {
                    target = &index.letters[i];
                    break;
                }
                if (pressed(BTN_IDX_LEFT) && letter < current) target = &index.letters[i];
            }
            if (target != NULL && (moved = page_load(&cache, target->page)) != NULL) {
                moved_pos = letter_start(&moved->page, lowered(target->letter));
            }
        }
        if (moved != NULL) {
            shown = moved;
            pos = moved_pos;
        }
        const StorePage* page = &shown->page;
        const StoreCart* cart = &page->carts[pos];
        if (pressed(BTN_IDX_A) && shown->installed[pos] != INSTALLED_CURRENT) {
            const char* problem = store_install(cart, launcher_progress);
            if (problem == NULL) shown->installed[pos] = INSTALLED_CURRENT;
            launcher_message(problem ? problem : "installed", cart->name);
            // the press that closed the message isn't this screen's
            input_ignore_held();
        }
        gfx_cls(0);
        launcher_cover(cart->cover);
        uint8_t first = pos == 0 || page->count <= LAUNCHER_VISIBLE ? 0 : MIN(pos - 1, page->count - LAUNCHER_VISIBLE);
        for (uint8_t i = 0; i < LAUNCHER_VISIBLE && first + i < page->count; i++) {
            uint8_t at = first + i;
            const StoreCart* listed = &page->carts[at];
            char state[12];
            if (shown->installed[at] == INSTALLED_CURRENT) snprintf(state, sizeof(state), "installed");
            else if (shown->installed[at] == INSTALLED_OUTDATED) snprintf(state, sizeof(state), "update");
            else snprintf(state, sizeof(state), "%luKB", (unsigned long)((listed->size + 1023) >> 10));
            launcher_text(listed->name, 10, 100 + i * 7, at == pos ? 9 : 7);
            launcher_text(state, 118 - 4 * strlen(state), 100 + i * 7, at == pos ? 9 : 5);
        }
        launcher_frame();
        // the neighbour about to be scrolled into, fetched once this frame shows rather than when it's needed; the
        // page shown stays the most recently used, so fetching a neighbour never evicts it
        char next[STORE_LINK_MAX + 1], prev[STORE_LINK_MAX + 1];
        snprintf(next, sizeof(next), "%s", pos + 2 >= page->count ? page->next : "");
        snprintf(prev, sizeof(prev), "%s", pos <= 1 ? page->prev : "");
        shown->used = ++cache.clock;
        if (next[0] && page_find(&cache, next) == NULL) page_load(&cache, next);
        if (prev[0] && page_find(&cache, prev) == NULL) page_load(&cache, prev);
        shown->used = ++cache.clock;
    }
    page_cache_free(&cache);
    store_index_free(&index);
}

// ---- settings ----

typedef enum { SETTING_WIFI, SETTING_DOWNLOAD, SETTING_STORAGE, SETTING_BACK } SettingEntry;

typedef struct {
    SettingEntry entries[4];
    LauncherLine lines[4];
    uint8_t count;
} SettingsMenu;

// read once per visit rather than per frame: the network name is in NVS and the space used in the cart directory
static SettingsMenu settings_menu(void) {
    SettingsMenu menu = {0};
    if (store_supported()) {
        const char* network = store_network_name();
        menu.entries[menu.count] = SETTING_WIFI;
        menu.lines[menu.count] = (LauncherLine){.color = 7};
        // a 32-character network name is cut to what the line has room for
        snprintf(menu.lines[menu.count++].text, LAUNCHER_LINE_MAX + 1, "wi-fi: %.*s", LAUNCHER_LINE_MAX - 7,
                 network ? network : "set up");
        menu.entries[menu.count] = SETTING_DOWNLOAD;
        menu.lines[menu.count++] = (LauncherLine){"get carts", 7};
        StoreSpace space = store_space();
        menu.entries[menu.count] = SETTING_STORAGE;
        menu.lines[menu.count] = (LauncherLine){.color = 6};
        snprintf(menu.lines[menu.count++].text, LAUNCHER_LINE_MAX + 1, "storage %lu / %lu KB",
                 (unsigned long)(space.used >> 10), (unsigned long)(space.total >> 10));
    }
    menu.entries[menu.count] = SETTING_BACK;
    menu.lines[menu.count++] = (LauncherLine){"back", 7};
    return menu;
}

static void launcher_settings(void) {
    launcher_enter();
    uint8_t selected = 0;
    SettingsMenu menu = settings_menu();
    while (!wants_to_quit && !pressed(BTN_IDX_B)) {
        if (pressed(BTN_IDX_DOWN)) selected = (selected + 1) % menu.count;
        if (pressed(BTN_IDX_UP)) selected = (selected + menu.count - 1) % menu.count;
        if (pressed(BTN_IDX_A)) {
            switch (menu.entries[selected]) {
                case SETTING_WIFI: launcher_setup(); break;
                case SETTING_DOWNLOAD: launcher_store(); break;
                case SETTING_STORAGE: break;
                case SETTING_BACK: return;
            }
            // what it opened may have saved a network or installed carts
            menu = settings_menu();
            // the press that left the screen it opened isn't this one's
            input_ignore_held();
        }
        gfx_cls(0);
        launcher_box(menu.lines, menu.count, selected);
        launcher_frame();
    }
}

// ---- a cart's options ----

static bool launcher_confirm(const char* question, const char* name) {
    launcher_enter();
    LauncherLine lines[3] = {{.color = 7}, {.color = 9}, {"o: yes   x: no", 6}};
    snprintf(lines[0].text, sizeof(lines[0].text), "%s", question);
    snprintf(lines[1].text, sizeof(lines[1].text), "%s", name);
    while (!wants_to_quit) {
        if (pressed(BTN_IDX_A)) return true;
        if (pressed(BTN_IDX_B)) return false;
        gfx_cls(0);
        launcher_box(lines, 3, -1);
        launcher_frame();
    }
    return false;
}

// the catalogue's build of an installed cart, when it has a different one: carts are listed by name, so the search
// starts on the page the name's letter does and stops once names are past it
static void launcher_update(const char* id, const char* name) {
    launcher_busy("connecting...");
    StoreIndex index = store_index();
    if (index.state != STORE_READY) {
        launcher_message(store_state_text(index.state), NULL);
        return;
    }
    char link[STORE_LINK_MAX + 1];
    snprintf(link, sizeof(link), "%s", index.first);
    for (uint8_t i = 0; i < index.letter_count; i++) {
        if (lowered(index.letters[i].letter) == lowered(name[0])) snprintf(link, sizeof(link), "%s", index.letters[i].page);
    }
    bool found = false, past = false;
    // a catalogue whose pages link in a loop would otherwise never end
    for (uint16_t pages = 0; link[0] && !found && !past && pages <= index.count; pages++) {
        StorePage page = store_page(link);
        if (page.state != STORE_READY) break;
        for (uint8_t i = 0; i < page.count && !found && !past; i++) {
            const StoreCart* cart = &page.carts[i];
            past = lowered(cart->name[0]) > lowered(name[0]);
            if (strcmp(cart->id, id) != 0) continue;
            found = true;
            if (store_installed_current(cart)) {
                launcher_message("already up to date", name);
            } else {
                const char* problem = store_install(cart, launcher_progress);
                launcher_message(problem ? problem : "updated", name);
            }
        }
        snprintf(link, sizeof(link), "%s", page.next);
        store_page_free(&page);
    }
    store_index_free(&index);
    if (!found) launcher_message("not in the catalogue", name);
}

typedef enum { OPTION_UPDATE, OPTION_DELETE, OPTION_CANCEL } CartOption;

// the cart's id and name are copied: installing or deleting reloads the carts, which GameCart doesn't outlive
static void launcher_cart_options(const GameCart* cart) {
    launcher_enter();
    char id[CART_ID_MAX + 1], name[CART_NAME_MAX + 1];
    snprintf(id, sizeof(id), "%s", cart->id);
    snprintf(name, sizeof(name), "%s", cart->name);
    CartOption options[3] = {OPTION_UPDATE, OPTION_DELETE, OPTION_CANCEL};
    LauncherLine lines[3] = {{"update", 7}, {"delete", 7}, {"cancel", 7}};
    uint8_t count = 3, first = store_supported() ? 0 : 2;
    uint8_t selected = first;
    while (!wants_to_quit && !pressed(BTN_IDX_B)) {
        if (pressed(BTN_IDX_DOWN)) selected = selected + 1 < count ? selected + 1 : first;
        if (pressed(BTN_IDX_UP)) selected = selected > first ? selected - 1 : count - 1;
        if (pressed(BTN_IDX_A)) {
            switch (options[selected]) {
                case OPTION_UPDATE: launcher_update(id, name); break;
                case OPTION_DELETE:
                    if (launcher_confirm("delete this cart?", name)) {
                        const char* problem = store_remove(id);
                        if (problem) launcher_message(problem, name);
                    }
                    break;
                case OPTION_CANCEL: break;
            }
            return;
        }
        gfx_cls(0);
        launcher_box(lines + first, count - first, selected - first);
        launcher_frame();
    }
}

// ---- the carts ----

// entry 0 is settings, then the carts in their order; returns the cart to start, or -1 when quitting
int16_t launcher_run(void) {
    uint16_t highlighted = 0;
    bool changed = true;
    while (!wants_to_quit) {
        if (cart_catalogue_changed()) {
            assert(cart_catalogue_init());
            highlighted = 0;
            changed = true;
        }
        uint16_t entries = cart_count() + 1;
        if (pressed(BTN_IDX_DOWN)) highlighted = (highlighted + 1) % entries;
        if (pressed(BTN_IDX_UP)) highlighted = (highlighted + entries - 1) % entries;
        changed |= pressed(BTN_IDX_DOWN) || pressed(BTN_IDX_UP);
        if (highlighted == 0 && pressed(BTN_IDX_A)) {
            launcher_settings();
            // the radio is only for the network screens; it's off before anything runs
            store_offline();
            input_ignore_held();
            changed = true;
            continue;
        }
        if (highlighted > 0) {
            const GameCart* cart = cart_at(highlighted - 1);
            if (pressed(BTN_IDX_PAUSE)) {
                launcher_cart_options(cart);
                store_offline();
                input_ignore_held();
                changed = true;
                continue;
            }
            // carts built for another firmware's console API are listed greyed out, and don't start
            if ((pressed(BTN_IDX_A) || pressed(BTN_IDX_B)) && cart->runnable) return highlighted - 1;
        }
        if (changed) {
            gfx_cls(0);
            if (highlighted == 0) {
                launcher_label(NULL);
                launcher_text("settings", 48, 46, 7);
                // a new console has nothing to play until carts are downloaded
                if (cart_count() == 0) {
                    launcher_text("no carts yet:", 38, 60, 6);
                    launcher_text("get some in settings", 24, 68, 6);
                }
            } else {
                const GameCart* shown = cart_at(highlighted - 1);
                if (shown->section_len[CART_LABEL] > 0) {
                    uint8_t* packed = malloc(8192);
                    assert(packed != NULL);
                    cart_section_read(shown, CART_LABEL, 0, packed, 8192);
                    launcher_label(packed);
                    free(packed);
                } else {
                    launcher_label(NULL);
                }
            }
            drawHud();
            uint16_t first = highlighted < LAUNCHER_VISIBLE / 2 ? 0 : highlighted - LAUNCHER_VISIBLE / 2;
            for (uint16_t i = 0; i < LAUNCHER_VISIBLE && first + i < entries; i++) {
                uint16_t index = first + i;
                const char* name = index == 0 ? "settings" : cart_at(index - 1)->name;
                bool runnable = index == 0 || cart_at(index - 1)->runnable;
                uint8_t color = !runnable ? 5 : highlighted == index ? 9 : 7;
                launcher_text(name, 10, 100 + i * 7, color);
            }
            changed = false;
        }
        launcher_frame();
    }
    return -1;
}
