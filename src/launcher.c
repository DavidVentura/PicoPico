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
        case STORE_FAILED: return "can't read the catalogue";
    }
    abort();
}

// ---- network setup ----

static void launcher_setup(void) {
    launcher_enter();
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

static void launcher_store(void) {
    launcher_enter();
    launcher_busy("connecting...");
    StoreCatalogue catalogue = store_catalogue();
    if (catalogue.state != STORE_READY) {
        launcher_message(store_state_text(catalogue.state), NULL);
        return;
    }
    if (catalogue.count == 0) {
        store_catalogue_free(&catalogue);
        launcher_message("the catalogue is empty", NULL);
        return;
    }
    InstalledState* installed = malloc(catalogue.count * sizeof(InstalledState));
    assert(installed != NULL);
    for (uint16_t i = 0; i < catalogue.count; i++) installed[i] = launcher_installed(&catalogue.carts[i]);
    uint8_t* label = malloc(8192);
    assert(label != NULL);
    uint16_t highlighted = 0;
    bool changed = true, has_label = false;
    while (!wants_to_quit && !pressed(BTN_IDX_B)) {
        if (pressed(BTN_IDX_DOWN)) highlighted = (highlighted + 1) % catalogue.count;
        if (pressed(BTN_IDX_UP)) highlighted = (highlighted + catalogue.count - 1) % catalogue.count;
        changed |= pressed(BTN_IDX_DOWN) || pressed(BTN_IDX_UP);
        const StoreCart* cart = &catalogue.carts[highlighted];
        if (pressed(BTN_IDX_A) && installed[highlighted] != INSTALLED_CURRENT) {
            const char* problem = store_install(cart, launcher_progress);
            if (problem == NULL) installed[highlighted] = INSTALLED_CURRENT;
            launcher_message(problem ? problem : "installed", cart->name);
            // the press that closed the message isn't this screen's
            input_ignore_held();
            changed = true;
        }
        if (changed) {
            has_label = store_label(cart, label);
            changed = false;
        }
        gfx_cls(0);
        launcher_label(has_label ? label : NULL);
        uint16_t first = highlighted < LAUNCHER_VISIBLE / 2 ? 0 : highlighted - LAUNCHER_VISIBLE / 2;
        for (uint16_t i = 0; i < LAUNCHER_VISIBLE && first + i < catalogue.count; i++) {
            uint16_t index = first + i;
            const StoreCart* listed = &catalogue.carts[index];
            char state[12];
            if (installed[index] == INSTALLED_CURRENT) snprintf(state, sizeof(state), "installed");
            else if (installed[index] == INSTALLED_OUTDATED) snprintf(state, sizeof(state), "update");
            else snprintf(state, sizeof(state), "%luKB", (unsigned long)((listed->size + 1023) >> 10));
            uint8_t color = index == highlighted ? 9 : 7;
            launcher_text(listed->name, 10, 100 + i * 7, color);
            launcher_text(state, 118 - 4 * strlen(state), 100 + i * 7, index == highlighted ? 9 : 5);
        }
        launcher_frame();
    }
    free(label);
    free(installed);
    store_catalogue_free(&catalogue);
}

// ---- settings ----

typedef enum { SETTING_WIFI, SETTING_DOWNLOAD, SETTING_STORAGE, SETTING_BACK } SettingEntry;

static void launcher_settings(void) {
    launcher_enter();
    uint8_t selected = 0;
    while (!wants_to_quit && !pressed(BTN_IDX_B)) {
        SettingEntry entries[4];
        LauncherLine lines[4];
        uint8_t count = 0;
        if (store_supported()) {
            const char* network = store_network_name();
            entries[count] = SETTING_WIFI;
            lines[count] = (LauncherLine){.color = 7};
            // a 32-character network name is cut to what the line has room for
            snprintf(lines[count++].text, LAUNCHER_LINE_MAX + 1, "wi-fi: %.*s", LAUNCHER_LINE_MAX - 7,
                     network ? network : "set up");
            entries[count] = SETTING_DOWNLOAD;
            lines[count++] = (LauncherLine){"get carts", 7};
            StoreSpace space = store_space();
            entries[count] = SETTING_STORAGE;
            lines[count] = (LauncherLine){.color = 6};
            snprintf(lines[count++].text, LAUNCHER_LINE_MAX + 1, "storage %lu / %lu KB",
                     (unsigned long)(space.used >> 10), (unsigned long)(space.total >> 10));
        }
        entries[count] = SETTING_BACK;
        lines[count++] = (LauncherLine){"back", 7};
        if (pressed(BTN_IDX_DOWN)) selected = (selected + 1) % count;
        if (pressed(BTN_IDX_UP)) selected = (selected + count - 1) % count;
        if (pressed(BTN_IDX_A)) {
            switch (entries[selected]) {
                case SETTING_WIFI: launcher_setup(); break;
                case SETTING_DOWNLOAD: launcher_store(); break;
                case SETTING_STORAGE: break;
                case SETTING_BACK: return;
            }
            // the press that left the screen it opened isn't this one's
            input_ignore_held();
        }
        gfx_cls(0);
        launcher_box(lines, count, selected);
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

// the catalogue's build of an installed cart, when it has a different one
static void launcher_update(const char* id, const char* name) {
    launcher_busy("connecting...");
    StoreCatalogue catalogue = store_catalogue();
    if (catalogue.state != STORE_READY) {
        launcher_message(store_state_text(catalogue.state), NULL);
        return;
    }
    const StoreCart* found = NULL;
    for (uint16_t i = 0; i < catalogue.count; i++) {
        if (strcmp(catalogue.carts[i].id, id) == 0) found = &catalogue.carts[i];
    }
    if (found == NULL) {
        launcher_message("not in the catalogue", name);
    } else if (store_installed_current(found)) {
        launcher_message("already up to date", name);
    } else {
        const char* problem = store_install(found, launcher_progress);
        launcher_message(problem ? problem : "updated", name);
    }
    store_catalogue_free(&catalogue);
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
