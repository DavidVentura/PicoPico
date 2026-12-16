// The pause menu, opened with the pause button: the cart freezes under a list of continue, the cart's own
// entries from menuitem(), options, reset and exit; options is a page of its own with the console's settings.

#include "rt.h"

#define MENU_ITEM_SLOTS 5
// pico-8 cuts labels to what fits in its menu
#define MENU_LABEL_MAX 16
// suppresses the next press of pause, for carts that use the button themselves
#define MENU_SUPPRESS_ADDR 0x5f30

static void frame_present(void);

typedef struct {
    bool used;
    uint8_t label[MENU_LABEL_MAX];
    uint8_t label_len;
    rt_value callback;
} MenuItem;

static MenuItem menu_items[MENU_ITEM_SLOTS];

typedef enum {
    ENTRY_CONTINUE, ENTRY_ITEM, ENTRY_BREADCRUMB, ENTRY_OPTIONS, ENTRY_RESET, ENTRY_EXIT,
    ENTRY_VOLUME, ENTRY_BRIGHTNESS, ENTRY_BACK
} EntryKind;

typedef enum { PAGE_MAIN, PAGE_OPTIONS } MenuPage;

typedef struct {
    EntryKind kind;
    uint8_t slot;   // for ENTRY_ITEM, its menu_items slot
} MenuEntry;

typedef struct {
    MenuEntry entries[MENU_ITEM_SLOTS + 6];
    uint8_t count;
} MenuEntries;

typedef enum {
    MENU_STAY, MENU_CONTINUE, MENU_RESET, MENU_EXIT, MENU_BACK, MENU_CALLBACK, MENU_ADJUST, MENU_OPTIONS, MENU_MAIN
} MenuOutcome;

// Left and right step through an entry's values, so the menu stays open to try each; O picks the entry, which
// closes the menu unless the callback returns true.
typedef enum { CALLBACK_CLOSES_UNLESS_KEPT, CALLBACK_STAYS_OPEN } CallbackClose;

typedef struct {
    MenuOutcome outcome;
    uint8_t selected;
    // for MENU_CALLBACK: the entry's slot, and its argument, the buttons as bits of btn()'s indices
    uint8_t slot;
    uint8_t buttons;
    CallbackClose close;
    // for MENU_ADJUST: which setting, one step down (-1) or up (1)
    SettingKind setting;
    int8_t delta;
} MenuStep;

void pause_menu_set_item(uint8_t slot, const uint8_t* label, uint16_t len, rt_value callback) {
    MenuItem* item = &menu_items[slot];
    item->used = true;
    item->label_len = MIN(len, MENU_LABEL_MAX);
    memcpy(item->label, label, item->label_len);
    rt_store(&item->callback, callback);
}

void pause_menu_clear_item(uint8_t slot) {
    rt_release(&menu_items[slot].callback);
    menu_items[slot] = (MenuItem){0};
}

// after rt_reset, whose objects the callbacks were: they are already gone, so nothing is released
void pause_menu_forget(void) {
    memset(menu_items, 0, sizeof(menu_items));
}

static MenuEntries menu_entries(const MenuItem items[MENU_ITEM_SLOTS], bool has_breadcrumb, MenuPage page) {
    MenuEntries e = {.count = 0};
    if (page == PAGE_OPTIONS) {
        e.entries[e.count++] = (MenuEntry){ENTRY_VOLUME, 0};
        e.entries[e.count++] = (MenuEntry){ENTRY_BRIGHTNESS, 0};
        e.entries[e.count++] = (MenuEntry){ENTRY_BACK, 0};
        return e;
    }
    e.entries[e.count++] = (MenuEntry){ENTRY_CONTINUE, 0};
    for (uint8_t i = 0; i < MENU_ITEM_SLOTS; i++) {
        if (items[i].used) e.entries[e.count++] = (MenuEntry){ENTRY_ITEM, i};
    }
    if (has_breadcrumb) e.entries[e.count++] = (MenuEntry){ENTRY_BREADCRUMB, 0};
    e.entries[e.count++] = (MenuEntry){ENTRY_OPTIONS, 0};
    e.entries[e.count++] = (MenuEntry){ENTRY_RESET, 0};
    e.entries[e.count++] = (MenuEntry){ENTRY_EXIT, 0};
    return e;
}

static uint8_t menu_entry_index(const MenuEntries* e, EntryKind kind) {
    for (uint8_t i = 0; i < e->count; i++) {
        if (e->entries[i].kind == kind) return i;
    }
    assert(false);
}

static MenuStep menu_step(const MenuEntries* e, MenuPage page, uint8_t selected, Nav nav) {
    const MenuStep stay = {.outcome = MENU_STAY, .selected = nav_menu_move(selected, e->count, nav)};
    if (nav == NAV_PAUSE) return (MenuStep){.outcome = MENU_CONTINUE, .selected = selected};
    if (nav == NAV_BACK) return (MenuStep){.outcome = page == PAGE_OPTIONS ? MENU_MAIN : MENU_CONTINUE, .selected = selected};
    if (nav != NAV_PICK && nav != NAV_LEFT && nav != NAV_RIGHT) return stay;
    const MenuEntry entry = e->entries[selected];
    const bool pick = nav == NAV_PICK;
    switch (entry.kind) {
        case ENTRY_VOLUME:
        case ENTRY_BRIGHTNESS:
            if (pick) return stay;
            return (MenuStep){.outcome = MENU_ADJUST, .selected = selected, .delta = nav == NAV_LEFT ? -1 : 1,
                              .setting = entry.kind == ENTRY_VOLUME ? SETTING_VOLUME : SETTING_BRIGHTNESS};
        case ENTRY_ITEM: {
            // a cart's entry hears left, right and O as btn() numbers them; X leaves the menu, as it does everywhere
            uint8_t button = nav == NAV_LEFT ? BTN_IDX_LEFT : nav == NAV_RIGHT ? BTN_IDX_RIGHT : BTN_IDX_A;
            return (MenuStep){.outcome = MENU_CALLBACK, .selected = selected, .slot = entry.slot, .buttons = 1 << button,
                              .close = pick ? CALLBACK_CLOSES_UNLESS_KEPT : CALLBACK_STAYS_OPEN};
        }
        case ENTRY_CONTINUE: return pick ? (MenuStep){.outcome = MENU_CONTINUE, .selected = selected} : stay;
        case ENTRY_RESET: return pick ? (MenuStep){.outcome = MENU_RESET, .selected = selected} : stay;
        case ENTRY_EXIT: return pick ? (MenuStep){.outcome = MENU_EXIT, .selected = selected} : stay;
        case ENTRY_BREADCRUMB: return pick ? (MenuStep){.outcome = MENU_BACK, .selected = selected} : stay;
        case ENTRY_OPTIONS: return pick ? (MenuStep){.outcome = MENU_OPTIONS, .selected = selected} : stay;
        case ENTRY_BACK: return pick ? (MenuStep){.outcome = MENU_MAIN, .selected = selected} : stay;
    }
    assert(false);
}

// "brightness " and a bar of SETTING_LEVEL_MAX cells is the longest built-in label
_Static_assert(11 + SETTING_LEVEL_MAX <= CONSOLE_LINE_MAX, "settings' bars fit a ConsoleLine");
_Static_assert(MENU_LABEL_MAX <= CONSOLE_LINE_MAX, "menuitem labels are copied into a ConsoleLine");
_Static_assert(BREADCRUMB_MAX <= CONSOLE_LINE_MAX, "breadcrumbs are copied into a ConsoleLine");

// a setting's name, padded so the bars line up, then a cell for each level: P8SCII 0x10 is a filled block
static ConsoleLine menu_setting_line(const char* name, uint8_t level) {
    ConsoleLine line = {.color = 7};
    line.len = snprintf(line.text, sizeof(line.text), "%-11s", name);
    for (uint8_t i = 0; i < SETTING_LEVEL_MAX; i++) line.text[line.len++] = i < level ? 0x10 : '-';
    line.text[line.len] = 0;
    return line;
}

static ConsoleLine menu_entry_line(const MenuEntry* entry) {
    ConsoleLine line = {.color = 7};
    switch (entry->kind) {
        case ENTRY_CONTINUE: return console_line("continue", 7);
        case ENTRY_RESET: return console_line("reset cart", 7);
        case ENTRY_EXIT: return console_line("exit", 7);
        case ENTRY_BREADCRUMB: return console_line(handoff.breadcrumb, 7);
        case ENTRY_OPTIONS: return console_line("options", 7);
        case ENTRY_BACK: return console_line("back", 7);
        case ENTRY_VOLUME: return menu_setting_line("volume", setting_level(SETTING_VOLUME));
        case ENTRY_BRIGHTNESS: return menu_setting_line("brightness", setting_level(SETTING_BRIGHTNESS));
        case ENTRY_ITEM:
            line.len = menu_items[entry->slot].label_len;
            memcpy(line.text, menu_items[entry->slot].label, line.len);
            return line;
    }
    assert(false);
}

static ConsoleBox menu_draw(const MenuEntries* e, uint8_t selected) {
    ConsoleLine lines[MENU_ITEM_SLOTS + 6];
    for (uint8_t i = 0; i < e->count; i++) lines[i] = menu_entry_line(&e->entries[i]);
    return console_box(lines, e->count, selected);
}

// the cart's drawing state, which the menu sets aside to draw as the console does at boot
typedef struct {
    DrawState_t draw;
    palidx_t pal_map[16];
    uint8_t screen_palette[16];
    palidx_t* target;
} CartLook;

static CartLook cart_look_save(void) {
    CartLook look = {.draw = drawstate, .target = draw_target};
    memcpy(look.pal_map, pal_map, sizeof(look.pal_map));
    memcpy(look.screen_palette, screen_palette, sizeof(look.screen_palette));
    return look;
}

static void cart_look_restore(const CartLook* look) {
    drawstate = look->draw;
    draw_target = look->target;
    memcpy(pal_map, look->pal_map, sizeof(pal_map));
    draw_colors_changes++;
    for (uint8_t i = 0; i < 16; i++) screen_color_set(i, look->screen_palette[i]);
}

// whether the callback asked for the menu to stay open; it may draw the cart's screen, which the menu then shows behind it
static bool menu_callback(uint8_t slot, uint8_t buttons, CartLook* look, palidx_t* frozen) {
    // an entry without a callback only closes the menu, when it's picked
    if (menu_items[slot].callback.tag == RT_NIL) return false;
    // the callback runs as the cart, with its own drawing state, and may change it
    cart_look_restore(look);
    memcpy(frontbuffer, frozen, sizeof(frontbuffer));
    rt_value args[1] = {RT_INT(buttons)};
    rt_value result = RT_NIL_V;
    rt_call(&result, 1, menu_items[slot].callback, args, 1);
    bool stay = rt_truthy(result);
    rt_release(&result);
    *look = cart_look_save();
    memcpy(frozen, frontbuffer, sizeof(frontbuffer));
    return stay;
}

// shows the menu until it's closed; resetting or exiting the cart doesn't come back
static void pause_menu_run(void) {
    palidx_t* frozen = malloc(sizeof(frontbuffer));
    assert(frozen != NULL);
    memcpy(frozen, frontbuffer, sizeof(frontbuffer));
    CartLook look = cart_look_save();
    input_owner_set(INPUT_CONSOLE);
    sound_pause_menu_set(PAUSE_MENU_OPEN);
    uint8_t selected = 0;
    MenuPage page = PAGE_MAIN;
    MenuOutcome outcome = MENU_STAY;
    while (outcome == MENU_STAY && !wants_to_quit) {
        // entries can change under the menu: a callback may add or remove items
        MenuEntries entries = menu_entries(menu_items, handoff.breadcrumb_cart != NULL, page);
        selected = MIN(selected, entries.count - 1);
        memcpy(frontbuffer, frozen, sizeof(frontbuffer));
        // the frame behind the menu keeps the cart's colors; the box shows in pico-8's own, as it does there
        engine_console_look();
        ConsoleBox box = menu_draw(&entries, selected);
        console_area_set((ConsoleArea){box.x, box.y, box.x + box.width, box.y + box.height});
        frame_present();
        // only the frame just presented has the box; anything the cart's callbacks show doesn't
        console_area_set((ConsoleArea){0});
        MenuStep step = menu_step(&entries, page, selected, system_menu_pressed ? NAV_PAUSE : nav_read(buttons_frame));
        selected = step.selected;
        outcome = step.outcome;
        if (outcome == MENU_CALLBACK) {
            bool kept = menu_callback(step.slot, step.buttons, &look, frozen);
            outcome = kept || step.close == CALLBACK_STAYS_OPEN ? MENU_STAY : MENU_CONTINUE;
        }
        if (outcome == MENU_ADJUST) {
            setting_adjust(step.setting, step.delta);
            outcome = MENU_STAY;
        }
        if (outcome == MENU_OPTIONS) {
            page = PAGE_OPTIONS;
            selected = 0;
            outcome = MENU_STAY;
        }
        // back on the main page, at the options entry it was opened from
        if (outcome == MENU_MAIN) {
            page = PAGE_MAIN;
            MenuEntries main = menu_entries(menu_items, handoff.breadcrumb_cart != NULL, PAGE_MAIN);
            selected = menu_entry_index(&main, ENTRY_OPTIONS);
            outcome = MENU_STAY;
        }
    }
    settings_save();
    input_owner_set(INPUT_CART);
    sound_pause_menu_set(PAUSE_MENU_CLOSED);
    memcpy(frontbuffer, frozen, sizeof(frontbuffer));
    free(frozen);
    cart_look_restore(&look);
    // the press that closed the menu isn't the cart's, nor the cart menu's after exiting
    input_ignore_held();
    if (outcome == MENU_RESET) cart_end(CART_RESTART);
    if (outcome == MENU_EXIT) cart_end(CART_EXIT);
    // back to the cart that loaded this one, as it would start from the console's menu
    if (outcome == MENU_BACK) handoff_load(handoff.breadcrumb_cart, NULL, 0, NULL, 0);
}

// 0x5f2e bit 0: the cart's screen palette stays on the frame it leaves when it stops or ends
#define KEEP_PALETTE_REGISTER 0x5f2e

// what stop() and a program that has run to its end leave on the screen, as pico-8 shows it: the cart's last frame
// under a bar, until a button is pressed; then the cart ends
_Noreturn void stop_screen_run(void) {
    palidx_t* frozen = malloc(sizeof(frontbuffer));
    assert(frozen != NULL);
    memcpy(frozen, frontbuffer, sizeof(frontbuffer));
    if (!(ram[KEEP_PALETTE_REGISTER - 0x4300] & 0x1)) {
        for (uint8_t i = 0; i < 16; i++) screen_color_set(i, i);
    }
    input_owner_set(INPUT_CONSOLE);
    input_ignore_held();
    bool pressed = false;
    while (!pressed && !wants_to_quit) {
        memcpy(frontbuffer, frozen, sizeof(frontbuffer));
        engine_console_look();
        gfx_rectfill(0, 120, SCREEN_WIDTH - 1, 120, 0);
        gfx_rectfill(0, 121, SCREEN_WIDTH - 1, 127, 6);
        const char* bar = "stopped. press button to exit";
        _print(bar, strlen(bar), 5, 122, 1);
        console_area_set((ConsoleArea){0, 120, SCREEN_WIDTH, 128});
        frame_present();
        console_area_set((ConsoleArea){0});
        for (uint8_t i = 0; i < BUTTON_COUNT; i++) pressed |= buttons_frame[i] != 0;
    }
    free(frozen);
    input_owner_set(INPUT_CART);
    input_ignore_held();
    cart_end(CART_EXIT);
}

// called after each frame's input poll
void pause_menu_poll(void) {
    // the way out a cart can't block, whatever it does with 0x5f30
    if (system_menu_pressed) {
        pause_menu_run();
        return;
    }
    if (!buttons_frame[BTN_IDX_PAUSE]) return;
    if (*ram_byte(MENU_SUPPRESS_ADDR)) {
        *ram_byte(MENU_SUPPRESS_ADDR) = 0;
        return;
    }
    pause_menu_run();
}
