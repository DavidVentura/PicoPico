// The console's own menu: the games to play, under get carts, which joins the network to browse the catalogue and
// sets it up when there's none to join. O picks and X goes back; in the catalogue, the pause button opens a game's
// options (its size, delete).

#define LAUNCHER_VISIBLE 3

static Nav launcher_nav(void) {
    return nav_read(buttons_frame);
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

// What a popup is drawn over: the screen as it was when the popup opened, so the cart it's about stays in view.
// Popups given none draw on a blank screen.
typedef struct {
    palidx_t* pixels;
} Backdrop;

static Backdrop backdrop_take(void) {
    Backdrop backdrop = {malloc(sizeof(frontbuffer))};
    assert(backdrop.pixels != NULL);
    memcpy(backdrop.pixels, frontbuffer, sizeof(frontbuffer));
    return backdrop;
}

static void backdrop_draw(const Backdrop* backdrop) {
    if (backdrop == NULL) {
        gfx_cls(0);
        return;
    }
    memcpy(frontbuffer, backdrop->pixels, sizeof(frontbuffer));
}

static void backdrop_free(Backdrop* backdrop) {
    free(backdrop->pixels);
    *backdrop = (Backdrop){0};
}

// "999 KB", "2.7 MB", " 16 MB": three digits at most, always six characters
typedef struct {
    char text[7];
} SizeText;

// Every size the console shows, as wide whatever it is, so text around it doesn't shift as it changes: a cart in KB,
// the store in MB. Rounded up, so nothing is shown smaller than it is.
static SizeText size_text(uint32_t bytes) {
    SizeText size;
    uint32_t kb = bytes / 1024 + (bytes % 1024 != 0);
    uint32_t tenths_mb = (uint32_t)(((uint64_t)bytes * 10 + 1024 * 1024 - 1) / (1024 * 1024));
    // each value in range of its format, which the compiler can't see without the % 1000s
    if (kb < 1000) snprintf(size.text, sizeof(size.text), "%3" PRIu32 " KB", kb % 1000);
    else if (tenths_mb < 100) snprintf(size.text, sizeof(size.text), "%" PRIu32 ".%" PRIu32 " MB", tenths_mb / 10 % 10, tenths_mb % 10);
    else snprintf(size.text, sizeof(size.text), "%3" PRIu32 " MB", (tenths_mb + 9) / 10 % 1000);
    return size;
}

// a message until O or X
static void launcher_message(const Backdrop* backdrop, const char* first, const char* second) {
    launcher_enter();
    ConsoleLine lines[2] = {console_line(first, 7), console_line(second ? second : "", 6)};
    Nav nav = NAV_NONE;
    while (!wants_to_quit && nav != NAV_PICK && nav != NAV_BACK) {
        backdrop_draw(backdrop);
        console_box(lines, second ? 2 : 1, -1);
        launcher_frame();
        nav = launcher_nav();
    }
}

static bool launcher_confirm(const Backdrop* backdrop, const char* question) {
    launcher_enter();
    ConsoleLine lines[2] = {console_line(question, 7), console_line("o: yes   x: no", 6)};
    Nav nav = NAV_NONE;
    while (!wants_to_quit && nav != NAV_PICK && nav != NAV_BACK) {
        backdrop_draw(backdrop);
        console_box(lines, 2, -1);
        launcher_frame();
        nav = launcher_nav();
    }
    return nav == NAV_PICK;
}

// a single frame saying what the console is busy with, shown before something that blocks
static void launcher_busy(const char* doing) {
    ConsoleLine line = console_line(doing, 7);
    gfx_cls(0);
    console_box(&line, 1, -1);
    launcher_frame();
}

// what downloads draw their progress over; the progress callback has no room to be told
static const Backdrop* progress_backdrop;

static void launcher_progress(uint32_t done, uint32_t total) {
    static uint32_t drawn;
    // a frame per 4KB is plenty, and the download isn't held up waiting on the screen
    if (done < total && done - drawn < 4096 && done > drawn) return;
    drawn = done;
    char text[CONSOLE_LINE_MAX + 1];
    snprintf(text, sizeof(text), "%s / %s", size_text(done).text, size_text(total).text);
    // the middle line is the bar's room
    ConsoleLine lines[3] = {console_line("downloading", 7), console_line("", 7), console_line(text, 6)};
    backdrop_draw(progress_backdrop);
    ConsoleBox box = console_box(lines, 3, -1);
    int16_t left = box.x + 12, right = box.x + box.width - 13, top = box.y + 12;
    gfx_rect(left, top, right, top + 5, 7);
    gfx_rectfill(left + 2, top + 2, left + 2 + (int32_t)(right - left - 4) * done / MAX(total, 1) - 1, top + 3, 11);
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
        case STORE_NO_NETWORK: return "no wi-fi set up yet";
        case STORE_CONNECTING: return "connecting";
        case STORE_CANCELLED: return "cancelled";
        case STORE_NETWORK_NOT_FOUND: return "wi-fi network not found";
        case STORE_WRONG_PASSWORD: return "wrong wi-fi password?";
        case STORE_NO_ADDRESS: return "no address from the network";
        case STORE_UNREACHABLE: return "can't connect to wi-fi";
        case STORE_NO_CATALOGUE: return "no catalogue set";
        case STORE_NO_SERVER: return "can't reach the catalogue";
        case STORE_NOT_SERVED: return "no carts for this firmware";
        case STORE_FAILED: return "can't read the catalogue";
    }
    abort();
}

// ---- network ----

// Joins the saved network with the screen alive: it says which network, and X gives up. STORE_READY once joined,
// STORE_CANCELLED for X, else why it couldn't.
static StoreState launcher_connect(void) {
    StoreState state = store_connect_begin();
    ConsoleLine lines[2] = {console_line("connecting to", 6), console_line(store_network_name(), 7)};
    Nav nav = NAV_NONE;
    for (uint32_t frame = 0; state == STORE_CONNECTING; frame++) {
        if (wants_to_quit || nav == NAV_BACK) {
            store_offline();
            return STORE_CANCELLED;
        }
        // dots that come and go, so a long wait doesn't look like a hang
        int dots = frame / 8 % 4;
        // padded to the same width, so the box doesn't change size with them
        snprintf(lines[0].text, sizeof(lines[0].text), "connecting to%.*s%.*s", dots, "...", 3 - dots, "   ");
        lines[0].len = strlen(lines[0].text);
        gfx_cls(0);
        console_box(lines, 2, -1);
        launcher_text("x: cancel", 46, 112, 5);
        launcher_frame();
        nav = launcher_nav();
        state = store_connect_poll();
    }
    return state;
}

// Why the catalogue can't be had, with the only way on: setting up the network, and the catalogue with it. Whether
// that was picked; X goes back instead.
static bool launcher_offline(StoreState why) {
    launcher_enter();
    const char* network = store_network_name();
    ConsoleLine lines[4] = {console_line(store_state_text(why), 7)};
    uint8_t count = 1;
    if (network != NULL) lines[count++] = console_line(network, 6);
    lines[count++] = console_line("", 7);
    lines[count++] = console_line("wi-fi settings", 7);
    Nav nav = NAV_NONE;
    while (!wants_to_quit && nav != NAV_BACK) {
        if (nav == NAV_PICK) return true;
        gfx_cls(0);
        console_box(lines, count, count - 1);
        launcher_frame();
        nav = launcher_nav();
    }
    return false;
}

// the phone setup page; whether it saved a network
static bool launcher_setup(void) {
    launcher_enter();
    // starting the access point and scanning for the networks to offer takes a few seconds
    launcher_busy("starting wi-fi setup...");
    const char* network = store_setup_begin();
    ConsoleLine lines[4] = {console_line("on your phone, join", 6), console_line(network, 7), console_line("and open", 6),
                            console_line("192.168.4.1", 7)};
    Nav nav = NAV_NONE;
    while (!wants_to_quit && nav != NAV_BACK && !store_setup_saved()) {
        gfx_cls(0);
        console_box(lines, 4, -1);
        launcher_text("x: cancel", 46, 112, 5);
        launcher_frame();
        nav = launcher_nav();
    }
    bool saved = store_setup_saved();
    store_offline();
    return saved;
}

// ---- lists: the carts, and the catalogue's ----

// A list shows its selected entry's picture above a few rows; the rows scroll to keep the selected one second when
// there are entries above it.
static uint16_t list_first(uint16_t pos, uint16_t count) {
    return pos == 0 || count <= LAUNCHER_VISIBLE ? 0 : MIN(pos - 1, count - LAUNCHER_VISIBLE);
}

// a row: the entry's name, and on the right what state it's in, if any; dim for an entry that can't be picked,
// which stays grey when selected so it doesn't look like it could be
static void list_row(uint8_t slot, const char* name, const char* state, bool selected, bool dim) {
    int16_t y = 100 + slot * 7;
    launcher_text(name, 10, y, dim ? (selected ? 6 : 5) : selected ? 9 : 7);
    launcher_text(state, 118 - 4 * strlen(state), y, selected && !dim ? 9 : 5);
}

// ---- downloading games ----

// a catalogue game as the console stands with it
typedef struct {
    InstalledState installed;
    // checked before downloading, so a game without room says so rather than failing after the wait
    bool fits;
} ListedGame;

static ListedGame listed_state(const StoreGame* game) {
    InstalledState installed = store_installed(game);
    return (ListedGame){installed, installed == INSTALLED_CURRENT || store_fits(game)};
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
    ListedGame* listed;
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
        free(cache->slots[i].listed);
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
        free(oldest->listed);
    }
    *oldest = (CachedPage){.page = page, .used = ++cache->clock};
    snprintf(oldest->link, sizeof(oldest->link), "%s", link);
    oldest->listed = malloc(page.count * sizeof(ListedGame));
    assert(oldest->listed != NULL);
    for (uint8_t i = 0; i < page.count; i++) oldest->listed[i] = listed_state(&page.games[i]);
    return oldest;
}

// installing or deleting changes the space left, and so what fits, for every game listed
static void page_cache_refresh(PageCache* cache) {
    for (uint8_t s = 0; s < STORE_CACHED_PAGES; s++) {
        CachedPage* slot = &cache->slots[s];
        for (uint8_t i = 0; slot->link[0] && i < slot->page.count; i++) slot->listed[i] = listed_state(&slot->page.games[i]);
    }
}

// A catalogue game's options, from the pause button, over the game's cover: its size and the room left, and delete
// when it's installed. Whether it deleted it.
static bool launcher_store_options(const Backdrop* backdrop, const StoreGame* game, ListedGame listed) {
    launcher_enter();
    StoreSpace space = store_space();
    char size[CONSOLE_LINE_MAX + 1], free_space[CONSOLE_LINE_MAX + 1];
    snprintf(size, sizeof(size), "size %s", size_text(game->size).text);
    snprintf(free_space, sizeof(free_space), "free %s of %s", size_text(space.total - space.used).text,
             size_text(space.total).text);
    // the sizes, then what can be picked
    ConsoleLine lines[4] = {console_line(size, 6), console_line(free_space, 6)};
    const uint8_t info = 2;
    bool installed = listed.installed != INSTALLED_NONE;
    uint8_t options = 0;
    if (installed) lines[info + options++] = console_line("delete", 7);
    lines[info + options++] = console_line("cancel", 7);
    uint8_t selected = 0;
    Nav nav = NAV_NONE;
    while (!wants_to_quit && nav != NAV_BACK) {
        selected = nav_menu_move(selected, options, nav);
        if (nav == NAV_PICK) {
            if (!installed || selected != 0 || !launcher_confirm(backdrop, "delete this game?")) return false;
            const char* problem = store_remove(game->id);
            if (problem) launcher_message(backdrop, problem, NULL);
            return problem == NULL;
        }
        backdrop_draw(backdrop);
        console_box(lines, info + options, info + selected);
        launcher_frame();
        nav = launcher_nav();
    }
    return false;
}

// where a letter jump lands on the page the index gives: the first game there with the letter
static uint8_t letter_start(const StorePage* page, char letter) {
    for (uint8_t i = 0; i < page->count; i++) {
        if (nav_lowered(page->games[i].name[0]) == letter) return i;
    }
    return 0;
}

// The catalogue, once the network is joined, until X. STORE_READY after browsing it, else why it couldn't be shown,
// which the catalogue's address in the network's settings may be behind.
static StoreState launcher_catalogue(void) {
    launcher_enter();
    launcher_busy("loading the catalogue...");
    StoreIndex index = store_index();
    if (index.state != STORE_READY) return index.state;
    if (index.count == 0) {
        store_index_free(&index);
        launcher_message(NULL, "the catalogue is empty", NULL);
        return STORE_READY;
    }
    PageCache cache = {0};
    CachedPage* shown = page_load(&cache, index.first);
    if (shown == NULL) {
        store_index_free(&index);
        return STORE_FAILED;
    }
    // the index's letters, lowercase, for jumping by them
    char letters[STORE_LETTERS_MAX];
    for (uint8_t i = 0; i < index.letter_count; i++) letters[i] = nav_lowered(index.letters[i].letter);
    uint8_t pos = 0;
    Nav nav = NAV_NONE;
    while (!wants_to_quit && nav != NAV_BACK) {
        CachedPage* moved = NULL;
        uint8_t moved_pos = 0;
        if (nav == NAV_DOWN) {
            if (pos + 1 < shown->page.count) pos++;
            else if (shown->page.next[0]) moved = page_load(&cache, shown->page.next);
        }
        if (nav == NAV_UP) {
            if (pos > 0) pos--;
            else if (shown->page.prev[0] && (moved = page_load(&cache, shown->page.prev)) != NULL) moved_pos = moved->page.count - 1;
        }
        if (nav == NAV_LEFT || nav == NAV_RIGHT) {
            int16_t target = nav_letter(letters, index.letter_count, nav_lowered(shown->page.games[pos].name[0]), nav);
            if (target >= 0 && (moved = page_load(&cache, index.letters[target].page)) != NULL) {
                moved_pos = letter_start(&moved->page, letters[target]);
            }
        }
        if (moved != NULL) {
            shown = moved;
            pos = moved_pos;
        }
        const StorePage* page = &shown->page;
        const StoreGame* game = &page->games[pos];
        // an installed game that's the catalogue's own build has nothing to pick
        bool wanted = shown->listed[pos].installed != INSTALLED_CURRENT;
        // popups go over the screen as last drawn, which is still in the frame buffer: this game's cover and its row
        if (nav == NAV_PICK && wanted && !shown->listed[pos].fits) {
            Backdrop backdrop = backdrop_take();
            launcher_message(&backdrop, "not enough free space", "delete carts to make room");
            backdrop_free(&backdrop);
            input_ignore_held();
        } else if (nav == NAV_PICK && wanted) {
            Backdrop backdrop = backdrop_take();
            progress_backdrop = &backdrop;
            const char* problem = store_install(game, launcher_progress);
            progress_backdrop = NULL;
            page_cache_refresh(&cache);
            // the progress box going away, and the row's state, say it worked
            if (problem) launcher_message(&backdrop, problem, NULL);
            backdrop_free(&backdrop);
            // the press that closed the message isn't this screen's
            input_ignore_held();
        }
        if (nav == NAV_PAUSE) {
            Backdrop backdrop = backdrop_take();
            if (launcher_store_options(&backdrop, game, shown->listed[pos])) page_cache_refresh(&cache);
            backdrop_free(&backdrop);
            input_ignore_held();
        }
        gfx_cls(0);
        launcher_cover(game->cover);
        uint16_t first = list_first(pos, page->count);
        for (uint8_t i = 0; i < LAUNCHER_VISIBLE && first + i < page->count; i++) {
            uint8_t at = first + i;
            char state[12];
            // installed and the same build as the catalogue's: nothing to say
            if (shown->listed[at].installed == INSTALLED_CURRENT) state[0] = 0;
            else if (!shown->listed[at].fits) snprintf(state, sizeof(state), "no room");
            // installed, but a build the catalogue no longer has, or one for another firmware
            else if (shown->listed[at].installed == INSTALLED_OUTDATED) snprintf(state, sizeof(state), "update");
            else snprintf(state, sizeof(state), "%s", size_text(page->games[at].size).text);
            list_row(i, page->games[at].name, state, at == pos, false);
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
        nav = launcher_nav();
    }
    page_cache_free(&cache);
    store_index_free(&index);
    return STORE_READY;
}

// Get carts: joins the saved network, as the console was set up, and shows the catalogue. With no network set up,
// or one that can't be joined (the console taken somewhere else), there's only setting one up, then joining again.
static void launcher_get_carts(void) {
    if (!store_supported()) {
        launcher_message(NULL, store_state_text(STORE_UNSUPPORTED), NULL);
        return;
    }
    StoreState state = launcher_connect();
    for (;;) {
        if (state == STORE_CANCELLED) return;
        if (state == STORE_READY) {
            state = launcher_catalogue();
            if (state == STORE_READY) return;
        }
        if (!launcher_offline(state)) return;
        if (launcher_setup()) state = launcher_connect();
    }
}

// ---- the carts ----

static int compare_cart_names(const void* a, const void* b) {
    const char* x = cart_at(*(const uint16_t*)a)->name;
    const char* y = cart_at(*(const uint16_t*)b)->name;
    for (; *x && nav_lowered(*x) == nav_lowered(*y); x++, y++) {
    }
    return (unsigned char)nav_lowered(*x) - (unsigned char)nav_lowered(*y);
}

// the games as listed, each by the cart it starts from, by name like the catalogue, so left and right jump by letter
// alike in both
typedef struct {
    // indices of cart_at
    uint16_t* order;
    uint16_t count;
    char* letters;
    uint8_t letter_count;
} CartList;

static CartList cart_list(void) {
    CartList list = {.order = malloc(MAX(cart_count(), 1) * sizeof(uint16_t)), .letters = malloc(MAX(cart_count(), 1))};
    assert(list.order != NULL && list.letters != NULL);
    for (uint16_t i = 0; i < cart_count(); i++) {
        if (strcmp(cart_at(i)->id, cart_at(i)->game) == 0) list.order[list.count++] = i;
    }
    qsort(list.order, list.count, sizeof(uint16_t), compare_cart_names);
    for (uint16_t i = 0; i < list.count; i++) {
        char letter = nav_lowered(cart_at(list.order[i])->name[0]);
        if (list.letter_count == 0 || list.letters[list.letter_count - 1] != letter) list.letters[list.letter_count++] = letter;
    }
    return list;
}

static void cart_list_free(CartList* list) {
    free(list->order);
    free(list->letters);
    *list = (CartList){0};
}

static const GameCart* listed_cart(const CartList* list, uint16_t entry) {
    return cart_at(list->order[entry - 1]);
}

// where a letter jump lands in the carts: the first with it, after settings
static uint16_t cart_letter_start(const CartList* list, char letter) {
    for (uint16_t i = 0; i < list->count; i++) {
        if (nav_lowered(cart_at(list->order[i])->name[0]) == letter) return i + 1;
    }
    assert(false);
}

static void launcher_carts_draw(const CartList* list, uint16_t highlighted) {
    uint16_t entries = list->count + 1;
    gfx_cls(0);
    if (highlighted == 0) {
        launcher_label(NULL);
        launcher_text("get carts", 46, 46, 7);
        // a new console has nothing to play until carts are downloaded
        if (list->count == 0) launcher_text("no carts yet", 40, 60, 6);
    } else {
        const GameCart* shown = listed_cart(list, highlighted);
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
    uint16_t first = list_first(highlighted, entries);
    for (uint16_t i = 0; i < LAUNCHER_VISIBLE && first + i < entries; i++) {
        uint16_t entry = first + i;
        if (entry == 0) {
            list_row(i, "get carts", "", highlighted == 0, false);
            continue;
        }
        const GameCart* cart = listed_cart(list, entry);
        // carts built for another firmware's console API are listed greyed out, and don't start; get carts updates them
        list_row(i, cart->name, cart->runnable ? "" : "outdated", highlighted == entry, !cart->runnable);
    }
}

// entry 0 is get carts, then the games by name; returns the cart to start, or -1 when quitting
int16_t launcher_run(void) {
    CartList list = cart_list();
    uint16_t highlighted = 0;
    bool changed = true;
    Nav nav = NAV_NONE;
    while (!wants_to_quit) {
        if (cart_catalogue_changed()) {
            assert(cart_catalogue_init());
            cart_list_free(&list);
            list = cart_list();
            highlighted = 0;
            changed = true;
        }
        uint16_t entries = list.count + 1;
        uint16_t was = highlighted;
        if (nav == NAV_DOWN && highlighted + 1 < entries) highlighted++;
        if (nav == NAV_UP && highlighted > 0) highlighted--;
        if (nav == NAV_LEFT || nav == NAV_RIGHT) {
            char current = highlighted == 0 ? 0 : nav_lowered(listed_cart(&list, highlighted)->name[0]);
            int16_t target = nav_letter(list.letters, list.letter_count, current, nav);
            if (target >= 0) highlighted = cart_letter_start(&list, list.letters[target]);
        }
        changed |= highlighted != was;
        if (highlighted == 0 && nav == NAV_PICK) {
            launcher_get_carts();
            // the radio is only for the network screens; it's off before anything runs
            store_offline();
            input_ignore_held();
            // round again before drawing: carts installed or deleted are read in first
            changed = true;
            nav = NAV_NONE;
            continue;
        }
        if (highlighted > 0 && nav == NAV_PICK && listed_cart(&list, highlighted)->runnable) {
            int16_t start = list.order[highlighted - 1];
            cart_list_free(&list);
            return start;
        }
        const GameCart* asked = handoff_take_request();
        for (uint16_t i = 0; asked != NULL && i < cart_count(); i++) {
            if (cart_at(i) != asked) continue;
            cart_list_free(&list);
            return i;
        }
        if (changed) {
            launcher_carts_draw(&list, highlighted);
            changed = false;
        }
        launcher_frame();
        nav = launcher_nav();
    }
    cart_list_free(&list);
    return -1;
}
