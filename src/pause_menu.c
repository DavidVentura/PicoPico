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

typedef struct {
    MenuOutcome outcome;
    uint8_t selected;
    // for MENU_CALLBACK: the entry's slot, and its argument, the buttons as bits of btn()'s indices
    uint8_t slot;
    uint8_t buttons;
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

static MenuStep menu_step(const MenuEntries* e, uint8_t selected, const uint8_t pressed[BUTTON_COUNT]) {
    if (pressed[BTN_IDX_PAUSE]) return (MenuStep){.outcome = MENU_CONTINUE, .selected = selected};
    if (pressed[BTN_IDX_UP]) return (MenuStep){.outcome = MENU_STAY, .selected = (selected + e->count - 1) % e->count};
    if (pressed[BTN_IDX_DOWN]) return (MenuStep){.outcome = MENU_STAY, .selected = (selected + 1) % e->count};
    MenuEntry entry = e->entries[selected];
    uint8_t buttons = 0;
    for (uint8_t b = BTN_IDX_LEFT; b <= BTN_IDX_B; b++) {
        if (b != BTN_IDX_UP && b != BTN_IDX_DOWN && pressed[b]) buttons |= 1 << b;
    }
    if (buttons == 0) return (MenuStep){.outcome = MENU_STAY, .selected = selected};
    bool confirm = buttons & ((1 << BTN_IDX_A) | (1 << BTN_IDX_B));
    int8_t delta = pressed[BTN_IDX_LEFT] ? -1 : pressed[BTN_IDX_RIGHT] ? 1 : 0;
    switch (entry.kind) {
        case ENTRY_VOLUME:
        case ENTRY_BRIGHTNESS:
            if (delta == 0) return (MenuStep){.outcome = MENU_STAY, .selected = selected};
            return (MenuStep){.outcome = MENU_ADJUST, .selected = selected, .delta = delta,
                              .setting = entry.kind == ENTRY_VOLUME ? SETTING_VOLUME : SETTING_BRIGHTNESS};
        case ENTRY_ITEM:
            return (MenuStep){.outcome = MENU_CALLBACK, .selected = selected, .slot = entry.slot, .buttons = buttons};
        case ENTRY_CONTINUE:
            return (MenuStep){.outcome = confirm ? MENU_CONTINUE : MENU_STAY, .selected = selected};
        case ENTRY_RESET:
            return (MenuStep){.outcome = confirm ? MENU_RESET : MENU_STAY, .selected = selected};
        case ENTRY_EXIT:
            return (MenuStep){.outcome = confirm ? MENU_EXIT : MENU_STAY, .selected = selected};
        case ENTRY_BREADCRUMB:
            return (MenuStep){.outcome = confirm ? MENU_BACK : MENU_STAY, .selected = selected};
        case ENTRY_OPTIONS:
            return (MenuStep){.outcome = confirm ? MENU_OPTIONS : MENU_STAY, .selected = selected};
        case ENTRY_BACK:
            return (MenuStep){.outcome = confirm ? MENU_MAIN : MENU_STAY, .selected = selected};
    }
    assert(false);
}

// "brightness " and a bar of SETTING_LEVEL_MAX cells is the longest built-in label
#define MENU_TEXT_MAX (11 + SETTING_LEVEL_MAX)
_Static_assert(MENU_LABEL_MAX <= MENU_TEXT_MAX, "menuitem labels are copied into MenuLabel");
_Static_assert(BREADCRUMB_MAX <= MENU_TEXT_MAX, "breadcrumbs are copied into MenuLabel");

typedef struct {
    char text[MENU_TEXT_MAX + 1];
    uint8_t len;
} MenuLabel;

static MenuLabel menu_label_text(const char* text) {
    MenuLabel label;
    label.len = snprintf(label.text, sizeof(label.text), "%s", text);
    return label;
}

// a setting's name, padded so the bars line up, then a cell for each level: P8SCII 0x10 is a filled block
static MenuLabel menu_setting_label(const char* name, uint8_t level) {
    MenuLabel label;
    label.len = snprintf(label.text, sizeof(label.text), "%-11s", name);
    for (uint8_t i = 0; i < SETTING_LEVEL_MAX; i++) label.text[label.len++] = i < level ? 0x10 : '-';
    label.text[label.len] = 0;
    return label;
}

static MenuLabel menu_entry_label(const MenuEntry* entry) {
    MenuLabel label;
    switch (entry->kind) {
        case ENTRY_CONTINUE: return menu_label_text("continue");
        case ENTRY_RESET: return menu_label_text("reset cart");
        case ENTRY_EXIT: return menu_label_text("exit");
        case ENTRY_BREADCRUMB: return menu_label_text(handoff.breadcrumb);
        case ENTRY_OPTIONS: return menu_label_text("options");
        case ENTRY_BACK: return menu_label_text("back");
        case ENTRY_VOLUME: return menu_setting_label("volume", setting_level(SETTING_VOLUME));
        case ENTRY_BRIGHTNESS: return menu_setting_label("brightness", setting_level(SETTING_BRIGHTNESS));
        case ENTRY_ITEM:
            label.len = menu_items[entry->slot].label_len;
            memcpy(label.text, menu_items[entry->slot].label, label.len);
            return label;
    }
    assert(false);
}

static void menu_draw(const MenuEntries* e, uint8_t selected) {
    // as wide as the page's longest label, so the short main page doesn't take the options page's width
    uint8_t longest = 0;
    for (uint8_t i = 0; i < e->count; i++) longest = MAX(longest, menu_entry_label(&e->entries[i]).len);
    const int16_t width = 4 * longest + 16;
    const int16_t height = 8 * e->count + 6;
    const int16_t x0 = (SCREEN_WIDTH - width) / 2, y0 = (SCREEN_HEIGHT - height) / 2;
    gfx_rectfill(x0, y0, x0 + width - 1, y0 + height - 1, 0);
    gfx_rect(x0 + 1, y0 + 1, x0 + width - 2, y0 + height - 2, 7);
    for (uint8_t i = 0; i < e->count; i++) {
        MenuLabel label = menu_entry_label(&e->entries[i]);
        int16_t y = y0 + 4 + 8 * i;
        // P8SCII 0x17 is the right-pointing triangle
        if (i == selected) _print("\x17", 1, x0 + 4, y, 7);
        _print(label.text, label.len, x0 + 12, y, 7);
    }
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
    for (uint8_t i = 0; i < 16; i++) screen_color_set(i, look->screen_palette[i]);
}

static bool menu_callback(uint8_t slot, uint8_t buttons, CartLook* look) {
    // an entry without a callback only closes the menu
    if (menu_items[slot].callback.tag == RT_NIL) return false;
    // the callback runs as the cart, with its own drawing state, and may change it
    cart_look_restore(look);
    rt_value args[1] = {RT_INT(buttons)};
    rt_value result = RT_NIL_V;
    rt_call(&result, 1, menu_items[slot].callback, args, 1);
    bool stay = rt_truthy(result);
    rt_release(&result);
    *look = cart_look_save();
    return stay;
}

// shows the menu until it's closed; resetting or exiting the cart doesn't come back
static void pause_menu_run(void) {
    uint32_t paused_at = now();
    palidx_t* frozen = malloc(sizeof(frontbuffer));
    assert(frozen != NULL);
    memcpy(frozen, frontbuffer, sizeof(frontbuffer));
    CartLook look = cart_look_save();
    input_owner_set(INPUT_CONSOLE);
    uint8_t selected = 0;
    MenuPage page = PAGE_MAIN;
    MenuOutcome outcome = MENU_STAY;
    while (outcome == MENU_STAY && !wants_to_quit) {
        // entries can change under the menu: a callback may add or remove items
        MenuEntries entries = menu_entries(menu_items, handoff.breadcrumb_cart != NULL, page);
        selected = MIN(selected, entries.count - 1);
        memcpy(frontbuffer, frozen, sizeof(frontbuffer));
        engine_boot_look();
        menu_draw(&entries, selected);
        frame_present();
        MenuStep step = menu_step(&entries, selected, buttons_frame);
        selected = step.selected;
        outcome = step.outcome;
        if (outcome == MENU_CALLBACK) outcome = menu_callback(step.slot, step.buttons, &look) ? MENU_STAY : MENU_CONTINUE;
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
    memcpy(frontbuffer, frozen, sizeof(frontbuffer));
    free(frozen);
    cart_look_restore(&look);
    // the press that closed the menu isn't the cart's, nor the cart menu's after exiting
    input_ignore_held();
    // time() stands still while paused
    bootup_time += now() - paused_at;
    if (outcome == MENU_RESET) cart_end(CART_RESTART);
    if (outcome == MENU_EXIT) cart_end(CART_EXIT);
    // back to the cart that loaded this one, as it would start from the console's menu
    if (outcome == MENU_BACK) handoff_load(handoff.breadcrumb_cart, NULL, 0, NULL, 0);
}

// called after each frame's input poll
void pause_menu_poll(void) {
    if (!buttons_frame[BTN_IDX_PAUSE]) return;
    if (mem_read(MENU_SUPPRESS_ADDR)) {
        mem_write(MENU_SUPPRESS_ADDR, 0);
        return;
    }
    pause_menu_run();
}
