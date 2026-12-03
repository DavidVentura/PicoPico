// What the console's own screens share, the pause menu's and the launcher's, so they all answer the buttons alike:
// up and down move, left and right step a setting or jump a list by letter, O picks, X goes back, and pause opens
// the options of what's selected. Menus wrap around at their ends; lists, which can span catalogue pages, don't.

typedef enum { NAV_NONE, NAV_UP, NAV_DOWN, NAV_LEFT, NAV_RIGHT, NAV_PICK, NAV_BACK, NAV_PAUSE } Nav;

// one action a frame; going back wins over anything pressed with it
static Nav nav_read(const uint8_t pressed[BUTTON_COUNT]) {
    if (pressed[BTN_IDX_B]) return NAV_BACK;
    if (pressed[BTN_IDX_PAUSE]) return NAV_PAUSE;
    if (pressed[BTN_IDX_A]) return NAV_PICK;
    if (pressed[BTN_IDX_UP]) return NAV_UP;
    if (pressed[BTN_IDX_DOWN]) return NAV_DOWN;
    if (pressed[BTN_IDX_LEFT]) return NAV_LEFT;
    if (pressed[BTN_IDX_RIGHT]) return NAV_RIGHT;
    return NAV_NONE;
}

static uint8_t nav_menu_move(uint8_t selected, uint8_t count, Nav nav) {
    if (nav == NAV_UP) return (selected + count - 1) % count;
    if (nav == NAV_DOWN) return (selected + 1) % count;
    return selected;
}

static char nav_lowered(char c) {
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

// The letter a left or right press jumps to, as its index in letters (ascending, lowercase), or -1 for none: right
// is the first letter after the current one, left the last before it. current is 0 above every letter.
static int16_t nav_letter(const char* letters, uint8_t count, char current, Nav nav) {
    int16_t target = -1;
    for (uint8_t i = 0; i < count; i++) {
        if (nav == NAV_RIGHT && letters[i] > current) return i;
        if (nav == NAV_LEFT && letters[i] < current && current != 0) target = i;
    }
    return target;
}

#define CONSOLE_LINE_MAX 32

// a line of a box; its text may hold any P8SCII, NULs included, hence the length
typedef struct {
    char text[CONSOLE_LINE_MAX + 1];
    uint8_t len;
    uint8_t color;
} ConsoleLine;

static ConsoleLine console_line(const char* text, uint8_t color) {
    ConsoleLine line = {.color = color};
    line.len = MIN(snprintf(line.text, sizeof(line.text), "%s", text), CONSOLE_LINE_MAX);
    return line;
}

// where a box went, for drawing more in it: line i's text is at x + 12, y + 4 + 8 * i
typedef struct {
    int16_t x, y, width;
} ConsoleBox;

// a box of lines in the middle of the screen, as wide as its longest, with a marker at the selected one (-1 for none)
static ConsoleBox console_box(const ConsoleLine* lines, uint8_t count, int8_t selected) {
    uint8_t longest = 0;
    for (uint8_t i = 0; i < count; i++) longest = MAX(longest, lines[i].len);
    const int16_t width = 4 * longest + 16, height = 8 * count + 6;
    const int16_t x0 = (SCREEN_WIDTH - width) / 2, y0 = (SCREEN_HEIGHT - height) / 2;
    gfx_rectfill(x0, y0, x0 + width - 1, y0 + height - 1, 0);
    gfx_rect(x0 + 1, y0 + 1, x0 + width - 2, y0 + height - 2, 7);
    for (uint8_t i = 0; i < count; i++) {
        int16_t y = y0 + 4 + 8 * i;
        // P8SCII 0x17 is the right-pointing triangle
        if (i == selected) _print("\x17", 1, x0 + 4, y, 7);
        _print(lines[i].text, lines[i].len, x0 + 12, y, lines[i].color);
    }
    return (ConsoleBox){x0, y0, width};
}
