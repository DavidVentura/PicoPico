// rawdraw draws through OpenGL in an X11 window, or through EGL on Android, and cnfa plays the sound (ALSA on Linux,
// OpenSL ES on Android). Like the SDL backend, everything touching the window runs on the thread that started the
// game (game_stack.h): GL wants its context used from the thread that made it, and on Android that thread also owns
// the activity's event loop.
#include <errno.h>
#include <pthread.h>
#include <sys/stat.h>
#include <time.h>
#ifdef ANDROID_BACKEND
#include <math.h>
#include <stdlib.h>
#include <unistd.h>
#include <android/input.h>
#include <android_native_app_glue.h>
#endif

#define CNFG_IMPLEMENTATION
#define CNFGOGL
#define CNFA_IMPLEMENTATION
#include "rawdraw/os_generic.h"
// rawdraw's Android driver has a handle_input of its own, which backend.h's would clash with in this file
#define handle_input rawdraw_handle_input
#include "rawdraw/CNFG.h"
#undef handle_input
#include "cnfa/CNFA.h"

#include "backend.h"
#include "game_stack.h"
#ifdef ANDROID_BACKEND
#include "network.h"
#endif
#ifndef ENGINE
#include "engine.c"
#endif
#include "data.h"

#define PICTURE_HEIGHT (SCREEN_HEIGHT + HUD_HEIGHT)

// the HUD in the top rows, then the game; uploaded at the console's size and scaled by the GPU
static uint32_t picture[SCREEN_WIDTH * PICTURE_HEIGHT];
static unsigned int picture_tex;

static FrameTiming perf_timing;

bool init_platform() {
    const char* perf = getenv("PICOPICO_PERF");
    if (perf == NULL || strcmp(perf, "0") == 0) {
        perf_timing = FRAME_TIMING_OFF;
        return true;
    }
    if (strcmp(perf, "1") != 0) {
        printf("PICOPICO_PERF must be 0 or 1, not '%s'\n", perf);
        return false;
    }
    perf_timing = FRAME_TIMING_ON;
    return true;
}

FrameTiming frame_timing(void) {
    return perf_timing;
}

TaskTime task_time(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (TaskTime){.wall_us = (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000};
}

uint32_t now() {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

typedef struct {
    int x, y, w, h;
} Rect;

static bool rect_has(Rect r, int x, int y) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

// Where things go on the screen: the picture as big as fits at a whole multiple of its size, and on a phone the
// touch controls in the room left, below it when upright and beside it when sideways.
typedef struct {
    Rect picture;
    Rect dpad, a, b, pause;
} Layout;

static Layout layout_for(int w, int h) {
    Layout l = {0};
#ifdef ANDROID_BACKEND
    bool upright = h > w;
    // the share of the screen the picture may take, leaving the rest to thumbs
    int room_w = upright ? w : w * 6 / 10;
    int room_h = upright ? h * 55 / 100 : h;
#else
    int room_w = w, room_h = h;
#endif
    int scale = room_w / SCREEN_WIDTH < room_h / PICTURE_HEIGHT ? room_w / SCREEN_WIDTH : room_h / PICTURE_HEIGHT;
    if (scale < 1) scale = 1;
    l.picture.w = SCREEN_WIDTH * scale;
    l.picture.h = PICTURE_HEIGHT * scale;
    l.picture.x = (w - l.picture.w) / 2;
#ifdef ANDROID_BACKEND
    if (upright) {
        int pad = w * 45 / 100;
        int button = pad * 2 / 5;
        l.picture.y = h / 20;
        int top = l.picture.y + l.picture.h;
        int mid = top + (h - top) / 2;
        l.dpad = (Rect){w / 20, mid - pad / 2, pad, pad};
        l.a = (Rect){w - w / 20 - button * 2, mid, button, button};
        l.b = (Rect){w - w / 20 - button, mid - button, button, button};
        l.pause = (Rect){w / 2 - button / 2, h - button, button, button / 2};
        return l;
    }
    int side = (w - l.picture.w) / 2;
    int pad = side * 85 / 100;
    int button = pad * 2 / 5;
    int mid = h / 2;
    int right = l.picture.x + l.picture.w;
    l.picture.y = (h - l.picture.h) / 2;
    l.dpad = (Rect){(side - pad) / 2, mid - pad / 2, pad, pad};
    l.a = (Rect){right + (side - button * 2) / 2, mid, button, button};
    l.b = (Rect){right + (side - button * 2) / 2 + button, mid - button, button, button};
    l.pause = (Rect){right + (side - button) / 2, h - button, button, button / 2};
#else
    l.picture.y = (h - l.picture.h) / 2;
#endif
    return l;
}

static Layout screen_layout(void) {
    short w, h;
    CNFGGetDimensions(&w, &h);
    return layout_for(w, h);
}

// what each finger, the keyboard and a gamepad hold, a bit per button; a button is held while any of them holds it
#define POINTERS 10
static uint8_t pointer_buttons[POINTERS];
static uint8_t key_buttons;
static bool quit_asked;

static uint8_t touched_buttons(const Layout* l, int x, int y) {
    if (rect_has(l->a, x, y)) return 1 << BTN_IDX_A;
    if (rect_has(l->b, x, y)) return 1 << BTN_IDX_B;
    if (rect_has(l->pause, x, y)) return 1 << BTN_IDX_PAUSE;
    // The pad is a disc read in eight slices: within 22.5 degrees of an axis (29/70 is tan 22.5) presses that way
    // alone, and between two axes both. The middle presses nothing, so a resting thumb doesn't drift into a
    // direction, and a thumb that slides a little past the rim keeps pressing.
    int r = l->dpad.w / 2;
    int dx = x - (l->dpad.x + r), dy = y - (l->dpad.y + r);
    int distance2 = dx * dx + dy * dy;
    if (distance2 < r * r / 16 || distance2 > r * r * 16 / 9) return 0;
    int ax = abs(dx), ay = abs(dy);
    uint8_t held = 0;
    if (ax * 70 > ay * 29) held |= 1 << (dx < 0 ? BTN_IDX_LEFT : BTN_IDX_RIGHT);
    if (ay * 70 > ax * 29) held |= 1 << (dy < 0 ? BTN_IDX_UP : BTN_IDX_DOWN);
    return held;
}

static uint8_t controls_held(void) {
    uint8_t held = key_buttons;
    for (uint8_t p = 0; p < POINTERS; p++) held |= pointer_buttons[p];
    return held;
}

static void key_set(uint8_t button, bool down) {
    if (down) key_buttons |= 1 << button;
    else key_buttons &= ~(1 << button);
}

#ifdef ANDROID_BACKEND
// Typing, which network setup asks for: while it's on, the phone's keyboard types into the text instead of pressing
// the controls, and a touch brings the keyboard back after the phone has put it away
typedef enum { TYPING_OFF, TYPING_ON, TYPING_ENTERED, TYPING_CANCELLED } TypingState;
static TypingState typing_state;
static char typed[CATALOGUE_URL_MAX];
static size_t typed_len;

static void typing_key(AInputEvent* event) {
    if (AKeyEvent_getAction(event) != AKEY_EVENT_ACTION_DOWN) return;
    int32_t code = AKeyEvent_getKeyCode(event);
    if (code == AKEYCODE_ENTER) {
        typing_state = TYPING_ENTERED;
        return;
    }
    if (code == AKEYCODE_BACK) {
        typing_state = TYPING_CANCELLED;
        return;
    }
    if (code == AKEYCODE_DEL) {
        if (typed_len > 0) typed[--typed_len] = 0;
        return;
    }
    int unicode = AndroidGetUnicodeChar(code, AKeyEvent_getMetaState(event));
    // what the console's font draws, and a catalogue's address is made of
    if (unicode < ' ' || unicode > '~' || typed_len + 1 >= sizeof(typed)) return;
    typed[typed_len++] = (char)unicode;
    typed[typed_len] = 0;
}

static void keyboard_on_host(void* show) {
    AndroidDisplayKeyboard(*(bool*)show);
}

static void typing_begin(const char* text) {
    typed_len = (size_t)snprintf(typed, sizeof(typed), "%s", text);
    typing_state = TYPING_ON;
    bool show = true;
    host_call(keyboard_on_host, &show);
}

// the text so far, and whether it's been entered or let go
static TypingState typing_poll(const char** text) {
    *text = typed;
    return typing_state;
}

static void typing_end(void) {
    typing_state = TYPING_OFF;
    bool show = false;
    host_call(keyboard_on_host, &show);
}

// rawdraw's own handler pops up the soft keyboard on every touch, so the console reads the activity's input itself
static int32_t android_input(struct android_app* app, AInputEvent* event) {
    if (typing_state == TYPING_ON) {
        if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_KEY) typing_key(event);
        else if ((AMotionEvent_getAction(event) & AMOTION_EVENT_ACTION_MASK) == AMOTION_EVENT_ACTION_UP) AndroidDisplayKeyboard(1);
        return 1;
    }
    if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_MOTION) {
        int32_t action = AMotionEvent_getAction(event);
        int32_t kind = action & AMOTION_EVENT_ACTION_MASK;
        size_t index = (action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
        Layout l = screen_layout();
        for (size_t i = 0; i < AMotionEvent_getPointerCount(event); i++) {
            int32_t id = AMotionEvent_getPointerId(event, i);
            if (id < 0 || id >= POINTERS) continue;
            bool lifted = kind == AMOTION_EVENT_ACTION_UP || kind == AMOTION_EVENT_ACTION_CANCEL ||
                          (kind == AMOTION_EVENT_ACTION_POINTER_UP && i == index);
            pointer_buttons[id] =
                lifted ? 0 : touched_buttons(&l, AMotionEvent_getX(event, i), AMotionEvent_getY(event, i));
        }
        return 1;
    }
    if (AInputEvent_getType(event) != AINPUT_EVENT_TYPE_KEY) return 0;
    bool down = AKeyEvent_getAction(event) == AKEY_EVENT_ACTION_DOWN;
    switch (AKeyEvent_getKeyCode(event)) {
        case AKEYCODE_DPAD_LEFT: key_set(BTN_IDX_LEFT, down); return 1;
        case AKEYCODE_DPAD_RIGHT: key_set(BTN_IDX_RIGHT, down); return 1;
        case AKEYCODE_DPAD_UP: key_set(BTN_IDX_UP, down); return 1;
        case AKEYCODE_DPAD_DOWN: key_set(BTN_IDX_DOWN, down); return 1;
        case AKEYCODE_BUTTON_A: case AKEYCODE_Z: key_set(BTN_IDX_A, down); return 1;
        case AKEYCODE_BUTTON_B: case AKEYCODE_X: key_set(BTN_IDX_B, down); return 1;
        // back opens the pause menu, which is where a game is left from
        case AKEYCODE_BACK: case AKEYCODE_BUTTON_START: case AKEYCODE_ENTER: key_set(BTN_IDX_PAUSE, down); return 1;
        default: return 0;
    }
}

// whether the activity is in the background, where the game waits; rawdraw's handler, which keeps the GL surface,
// sees every command too
static bool android_paused;
static void (*rawdraw_cmd)(struct android_app* app, int32_t cmd);

static void android_cmd(struct android_app* app, int32_t cmd) {
    if (cmd == APP_CMD_PAUSE) android_paused = true;
    if (cmd == APP_CMD_RESUME) android_paused = false;
    // a finger lifted or a key let go while the activity is away never reaches it, so what's held is let go as it
    // leaves rather than kept down for good
    if (cmd == APP_CMD_PAUSE || cmd == APP_CMD_LOST_FOCUS || cmd == APP_CMD_INPUT_CHANGED) {
        memset(pointer_buttons, 0, sizeof(pointer_buttons));
        key_buttons = 0;
    }
    // Android can make the activity again in this same process, but the engine starts only once: the process ends
    // with the activity, as it would if Android had killed it in the background, and the next one starts afresh.
    // Saves and settings are already written by then.
    if (cmd == APP_CMD_DESTROY) _exit(0);
    rawdraw_cmd(app, cmd);
}
#endif

// rawdraw's callbacks: keys on X11, and the window closing
void HandleKey(int keycode, int bDown) {
#ifndef ANDROID_BACKEND
    switch (keycode) {
        case CNFG_KEY_LEFT_ARROW: key_set(BTN_IDX_LEFT, bDown); break;
        case CNFG_KEY_RIGHT_ARROW: key_set(BTN_IDX_RIGHT, bDown); break;
        case CNFG_KEY_TOP_ARROW: key_set(BTN_IDX_UP, bDown); break;
        case CNFG_KEY_BOTTOM_ARROW: key_set(BTN_IDX_DOWN, bDown); break;
        case 'z': key_set(BTN_IDX_A, bDown); break;
        case 'x': key_set(BTN_IDX_B, bDown); break;
        case CNFG_KEY_ENTER: key_set(BTN_IDX_PAUSE, bDown); break;
        case CNFG_KEY_ESCAPE: case 'q': if (bDown) quit_asked = true; break;
    }
#endif
}
void HandleButton(int x, int y, int button, int bDown) {}
void HandleMotion(int x, int y, int mask) {}
int HandleDestroy() {
    quit_asked = true;
    return 0;
}

// GL lost everything with the surface when the activity went to the background
void HandleResume() {
    picture_tex = CNFGTexImage(picture, SCREEN_WIDTH, PICTURE_HEIGHT);
}
void HandleSuspend() {}

static void video_open(void* opened) {
#ifdef ANDROID_BACKEND
    CNFGSetupFullscreen("picopico", 0);
    gapp->onInputEvent = android_input;
    rawdraw_cmd = gapp->onAppCmd;
    gapp->onAppCmd = android_cmd;
#else
    if (CNFGSetup("picopico", SCREEN_WIDTH * 4, PICTURE_HEIGHT * 4) != 0) {
        *(bool*)opened = false;
        return;
    }
#endif
    picture_tex = CNFGTexImage(picture, SCREEN_WIDTH, PICTURE_HEIGHT);
    *(bool*)opened = true;
}

bool init_video() {
    memset(frontbuffer, 0, sizeof(frontbuffer));
    bool opened;
    host_call(video_open, &opened);
    return opened;
}

static void video_close_on_host(void* unused) {
    CNFGDeleteTex(picture_tex);
}

void video_close() {
    host_call(video_close_on_host, NULL);
}

static uint32_t rgba(color_t color) {
    uint8_t r = (color >> 11) << 3, g = ((color >> 5) & 0x3f) << 2, b = (color & 0x1f) << 3;
    // rawdraw's blit reads a texel's bytes backwards
    return ((uint32_t)r << 24) | ((uint32_t)g << 16) | ((uint32_t)b << 8) | 0xff;
}

void draw_hud() {
    for (uint8_t y = 0; y < HUD_HEIGHT; y++)
        for (uint8_t x = 0; x < SCREEN_WIDTH; x++) {
            uint16_t at = (x + y * SCREEN_WIDTH) * 2;
            picture[y * SCREEN_WIDTH + x] = rgba(((uint16_t)hud_buffer[at] << 8) | hud_buffer[at + 1]);
        }
}

static void control_draw(Rect r, bool held, uint32_t color) {
    CNFGColor(held ? 0xffffffff : color);
    CNFGTackRectangle(r.x, r.y, r.x + r.w, r.y + r.h);
}

#ifdef ANDROID_BACKEND
static void disc_draw(int cx, int cy, int r, uint32_t color) {
    enum { SIDES = 32 };
    RDPoint points[SIDES];
    for (int i = 0; i < SIDES; i++) {
        float angle = i * 2 * (float)M_PI / SIDES;
        points[i] = (RDPoint){(short)(cx + r * cosf(angle)), (short)(cy + r * sinf(angle))};
    }
    CNFGColor(color);
    CNFGTackPoly(points, SIDES);
}

// The pad: a disc with an arrow each way, and while it's pressed a knob toward where it's pressed, any of eight ways
static void dpad_draw(Rect d, uint8_t held) {
    int r = d.w / 2, cx = d.x + r, cy = d.y + r;
    disc_draw(cx, cy, r, 0x303030ff);
    const int ways[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (int i = 0; i < 4; i++) {
        int ux = ways[i][0], uy = ways[i][1];
        RDPoint arrow[3] = {
            {(short)(cx + ux * r * 85 / 100), (short)(cy + uy * r * 85 / 100)},
            {(short)(cx + ux * r * 6 / 10 - uy * r / 6), (short)(cy + uy * r * 6 / 10 + ux * r / 6)},
            {(short)(cx + ux * r * 6 / 10 + uy * r / 6), (short)(cy + uy * r * 6 / 10 - ux * r / 6)},
        };
        CNFGColor(0x606060ff);
        CNFGTackPoly(arrow, 3);
    }
    int px = ((held >> BTN_IDX_RIGHT) & 1) - ((held >> BTN_IDX_LEFT) & 1);
    int py = ((held >> BTN_IDX_DOWN) & 1) - ((held >> BTN_IDX_UP) & 1);
    if (px == 0 && py == 0) return;
    // a diagonal's knob as far out as a side's, not a corner's distance
    int reach = px != 0 && py != 0 ? r * 42 / 100 : r * 6 / 10;
    disc_draw(cx + px * reach, cy + py * reach, r * 3 / 10, 0xffffffff);
}
#endif

static void flip_on_host(void* unused) {
    Layout l = screen_layout();
    CNFGBGColor = 0x000000ff;
    CNFGClearFrame();
    glBindTexture(GL_TEXTURE_2D, picture_tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SCREEN_WIDTH, PICTURE_HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, picture);
    CNFGBlitTex(picture_tex, l.picture.x, l.picture.y, l.picture.w, l.picture.h);
#ifdef ANDROID_BACKEND
    uint8_t held = controls_held();
    dpad_draw(l.dpad, held);
    control_draw(l.a, held & (1 << BTN_IDX_A), 0xc03030ff);
    control_draw(l.b, held & (1 << BTN_IDX_B), 0x3060c0ff);
    control_draw(l.pause, held & (1 << BTN_IDX_PAUSE), 0x303030ff);
#endif
    CNFGSwapBuffers();
}

void gfx_flip() {
    const Presentation shown = presentation_now();
    for (uint8_t y = 0; y < SCREEN_HEIGHT; y++)
        for (uint8_t x = 0; x < SCREEN_WIDTH; x++)
            picture[(y + HUD_HEIGHT) * SCREEN_WIDTH + x] = rgba(shown_color(frontbuffer, &shown, palette, x, y));
    host_call(flip_on_host, NULL);
}

void delay(uint16_t ms) {
    OGUSleep(ms * 1000);
}

static void input_on_host(void* read) {
    bool open = CNFGHandleInput();
#ifdef ANDROID_BACKEND
    // in the background the game waits for the activity to come back
    while (android_paused && !quit_asked) {
        OGUSleep(50 * 1000);
        CNFGHandleInput();
    }
#endif
    InputRead* r = read;
    r->quit = !open || quit_asked;
    uint8_t held = controls_held();
    for (uint8_t i = 0; i < BUTTON_COUNT; i++) r->held[i] = (held >> i) & 1;
}

InputRead handle_input(void) {
    InputRead read;
    host_call(input_on_host, &read);
    return read;
}

static struct CNFADriver* cnfa;
static pthread_mutex_t sound_mutex = PTHREAD_MUTEX_INITIALIZER;
static volatile bool sound_active;

static void sound_fill(struct CNFADriver* sd, short* out, short* in, int framesp, int framesr) {
    sound_lock();
    if (sound_active) fill_buffer(out, framesp);
    else memset(out, 0, framesp * sizeof(short));
    sound_unlock();
}

void sound_lock() {
    pthread_mutex_lock(&sound_mutex);
}

void sound_unlock() {
    pthread_mutex_unlock(&sound_mutex);
}

// sound only plays while a cart runs
void audio_set_active(bool active) {
    sound_lock();
    sound_active = active;
    sound_unlock();
}

static void audio_open(void* unused) {
    cnfa = CNFAInit(NULL, "picopico", sound_fill, SAMPLE_RATE, 0, 1, 0, SAMPLES_PER_DURATION, NULL, NULL, NULL);
}

bool init_audio() {
    host_call(audio_open, NULL);
    if (cnfa == NULL) printf("no sound: cnfa found no output\n");
    // a machine without sound still plays
    return true;
}

// cart data goes to one file per cart id, beside the settings
static char data_dir[512];
#ifdef ANDROID_BACKEND
// the cart store's directory (src/cart_store_host.c), which is the app's own, so only known once it runs
static char android_store_dir[520];
#endif

static bool dir_make(const char* path) {
    if (mkdir(path, 0755) == 0 || errno == EEXIST) return true;
    printf("storage: can't create %s: %s\n", path, strerror(errno));
    return false;
}

bool init_storage() {
#ifdef ANDROID_BACKEND
    snprintf(data_dir, sizeof(data_dir), "%s", gapp->activity->internalDataPath);
    if (!dir_make(data_dir)) return false;
    snprintf(android_store_dir, sizeof(android_store_dir), "%s/carts", data_dir);
#else
    const char* home = getenv("HOME");
    if (home == NULL) {
        printf("storage: HOME isn't set\n");
        return false;
    }
    const char* parts[] = {"/.local", "/.local/share", "/.local/share/picopico"};
    for (uint8_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        snprintf(data_dir, sizeof(data_dir), "%s%s", home, parts[i]);
        if (!dir_make(data_dir)) return false;
    }
#endif
    char cartdata[600];
    snprintf(cartdata, sizeof(cartdata), "%s/cartdata", data_dir);
    return dir_make(cartdata);
}

bool storage_load_cartdata(const CartdataId* id, uint8_t data[CARTDATA_SIZE]) {
    char path[600];
    snprintf(path, sizeof(path), "%s/cartdata/%s", data_dir, id->text);
    FILE* f = fopen(path, "rb");
    if (f == NULL) return false;
    size_t got = fread(data, 1, CARTDATA_SIZE, f);
    fclose(f);
    if (got != CARTDATA_SIZE) rt_error("cartdata: %s is %zu bytes, not %d", path, got, CARTDATA_SIZE);
    return true;
}

void storage_save_cartdata(const CartdataId* id, const uint8_t data[CARTDATA_SIZE]) {
    char path[600];
    snprintf(path, sizeof(path), "%s/cartdata/%s", data_dir, id->text);
    FILE* f = fopen(path, "wb");
    if (f == NULL || fwrite(data, 1, CARTDATA_SIZE, f) != CARTDATA_SIZE) rt_error("cartdata: can't write %s", path);
    fclose(f);
}

bool storage_load_settings(Settings* out) {
    char path[600];
    snprintf(path, sizeof(path), "%s/settings", data_dir);
    FILE* f = fopen(path, "rb");
    if (f == NULL) return false;
    size_t got = fread(out, 1, sizeof(*out), f);
    fclose(f);
    return got == sizeof(*out);
}

void storage_save_settings(const Settings* settings) {
    char path[600];
    snprintf(path, sizeof(path), "%s/settings", data_dir);
    FILE* f = fopen(path, "wb");
    if (f == NULL || fwrite(settings, 1, sizeof(*settings), f) != sizeof(*settings))
        rt_error("settings: can't write %s", path);
    fclose(f);
}

// the system keeps the screen's brightness
void video_set_brightness(uint8_t level) {}

uint8_t current_hour() {
    time_t t = time(NULL);
    return localtime(&t)->tm_hour;
}

uint8_t current_minute() {
    time_t t = time(NULL);
    return localtime(&t)->tm_min;
}

uint8_t wifi_strength() {
#ifdef ANDROID_BACKEND
    // the phone doesn't tell an app without code its signal, only whether it's online
    return network_status() == NETWORK_CONNECTED ? 3 : 0;
#else
    // carts are built in, so there's no network to show
    return 0;
#endif
}

uint8_t battery_left() {
    return 3;
}
