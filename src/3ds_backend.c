// The Nintendo 3DS (libctru): the game on the top screen, scaled to its height, and the HUD with the console's log
// on the bottom one. Sound goes through the DSP, carts and their data live on the SD card, and the store downloads
// games over the system's own Wi-Fi.
#include <3ds.h>
#include <errno.h>
#include <malloc.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <time.h>
#include "backend.h"
#include "cart_loaded.h"
#include "network.h"
#ifndef ENGINE
#include "engine.c"
#endif
#include "data.h"

// everything the console keeps on the SD card: settings, cart data, and the installed carts (cart_store_host.c)
#define THREEDS_DIR "sdmc:/3ds/picopico"
#define THREEDS_CARTDATA_DIR THREEDS_DIR "/cartdata"
#define THREEDS_SETTINGS THREEDS_DIR "/settings"

// The top screen is 240 pixels high, so the 128 pixel screen is stretched to 240 square: most pixels become two
// wide and high, and one in sixteen stays one. The framebuffer is the screen turned a quarter, a column of 240 pixels after another
// from the left, each from the bottom up.
#define TOP_WIDTH 400
#define TOP_HEIGHT 240
#define SHOWN_SIZE 240
#define SHOWN_LEFT ((TOP_WIDTH - SHOWN_SIZE) / 2)
#define BOTTOM_WIDTH 320
#define BOTTOM_HEIGHT 240
// the HUD across the bottom screen's top, at twice its size
#define HUD_SCALE 2
#define HUD_LEFT ((BOTTOM_WIDTH - SCREEN_WIDTH * HUD_SCALE) / 2)
// the log takes the bottom screen's text rows under the HUD
#define LOG_FIRST_ROW ((HUD_HEIGHT * HUD_SCALE + 7) / 8 + 1)

// which pixel of the 128 each of the 240 shows
static uint8_t shown_source[SHOWN_SIZE];
// the frame as it's shown, row by row, before it's stretched into the framebuffer
static color_t shown_frame[SCREEN_WIDTH * SCREEN_HEIGHT];
static PrintConsole log_console;

// the frame report prints to the bottom screen's log, where a line a second would push everything else off
FrameTiming frame_timing(void) {
    return FRAME_TIMING_OFF;
}

TaskTime task_time(void) {
    return (TaskTime){.wall_us = svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000000)};
}

bool init_platform() {
    // a New 3DS runs at 804 MHz with its L2 cache once asked to; an old one stays at 268 MHz
    osSetSpeedupEnable(true);
    // the battery
    return R_SUCCEEDED(ptmuInit());
}

bool init_video() {
    gfxInit(GSP_RGB565_OES, GSP_RGB565_OES, false);
    consoleInit(GFX_BOTTOM, &log_console);
    consoleSetWindow(&log_console, 0, LOG_FIRST_ROW, BOTTOM_WIDTH / 8, BOTTOM_HEIGHT / 8 - LOG_FIRST_ROW);
    for (uint16_t i = 0; i < SHOWN_SIZE; i++) shown_source[i] = i * SCREEN_WIDTH / SHOWN_SIZE;
    memset(frontbuffer, 0, sizeof(frontbuffer));
    return true;
}

void video_close() {
    gfxExit();
}

void draw_hud() {
    uint16_t* fb = (uint16_t*)gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    for (uint16_t x = 0; x < SCREEN_WIDTH * HUD_SCALE; x++) {
        uint16_t* column = &fb[(HUD_LEFT + x) * BOTTOM_HEIGHT];
        for (uint16_t y = 0; y < HUD_HEIGHT * HUD_SCALE; y++) {
            uint16_t at = (y / HUD_SCALE * SCREEN_WIDTH + x / HUD_SCALE) * 2;
            column[BOTTOM_HEIGHT - 1 - y] = (uint16_t)hud_buffer[at] << 8 | hud_buffer[at + 1];
        }
    }
    gfxFlushBuffers();
}

// a frame with no screen mode, pointer or console area is the frontbuffer's pixels through the screen palette, or
// with the scanline palettes through a palette for each row; any of those moves pixels about, and goes one by one
static void shown_frame_convert(void) {
    const Presentation shown = presentation_now();
    const ConsoleArea console = shown.console;
    bool plain = shown.screen_mode == 0 && !shown.pointer && console.x0 >= console.x1;
    if (!plain) {
        for (uint8_t y = 0; y < SCREEN_HEIGHT; y++) {
            for (uint8_t x = 0; x < SCREEN_WIDTH; x++) {
                shown_frame[y * SCREEN_WIDTH + x] = shown_color(frontbuffer, &shown, palette, x, y);
            }
        }
        return;
    }
    for (uint8_t y = 0; y < SCREEN_HEIGHT; y++) {
        color_t scratch[16];
        const color_t* colors = row_colors(&shown.scanlines, palette, y, scratch);
        const palidx_t* row = &frontbuffer[y * SCREEN_WIDTH / 2];
        color_t* out = &shown_frame[y * SCREEN_WIDTH];
        // even pixels are in the low nibble
        for (uint8_t x = 0; x < SCREEN_WIDTH / 2; x++) {
            out[2 * x] = colors[row[x] & 0x0f];
            out[2 * x + 1] = colors[row[x] >> 4];
        }
    }
}

void gfx_flip() {
    shown_frame_convert();
    uint16_t* fb = (uint16_t*)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
    for (uint16_t x = 0; x < SHOWN_SIZE; x++) {
        uint16_t* column = &fb[(SHOWN_LEFT + x) * TOP_HEIGHT];
        const color_t* source = &shown_frame[shown_source[x]];
        for (uint16_t y = 0; y < SHOWN_SIZE; y++) {
            column[TOP_HEIGHT - 1 - y] = source[shown_source[y] * SCREEN_WIDTH];
        }
    }
    gfxFlushBuffers();
    gfxSwapBuffers();
}

void delay(uint16_t ms) {
    svcSleepThread((int64_t)ms * 1000000);
}

// the CPU's tick count: osGetTime is the calendar's clock, which can step (Azahar's does at boot, which stalled the
// frames paced on it for seconds)
uint32_t now() {
    return (uint32_t)(svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000));
}

// The d-pad and the circle pad are the arrows; B and Y, on the left, are O, A and X, on the right, are X, as z and
// x sit on a keyboard. START opens the pause menu, SELECT opens it
// even when the cart takes START for itself, and SELECT with START held quits to the HOME Menu.
#define KEYS_LEFT (KEY_DLEFT | KEY_CPAD_LEFT)
#define KEYS_RIGHT (KEY_DRIGHT | KEY_CPAD_RIGHT)
#define KEYS_UP (KEY_DUP | KEY_CPAD_UP)
#define KEYS_DOWN (KEY_DDOWN | KEY_CPAD_DOWN)
#define KEYS_O (KEY_B | KEY_Y)
#define KEYS_X (KEY_A | KEY_X)

InputRead handle_input(void) {
    // the HOME Menu closing the application, or the system shutting down
    if (!aptMainLoop()) return (InputRead){.quit = true};
    hidScanInput();
    uint32_t held = hidKeysHeld();
    if ((held & KEY_START) && (held & KEY_SELECT)) return (InputRead){.quit = true};
    const uint32_t keys[BUTTON_COUNT] = {
        [BTN_IDX_LEFT] = KEYS_LEFT, [BTN_IDX_RIGHT] = KEYS_RIGHT, [BTN_IDX_UP] = KEYS_UP, [BTN_IDX_DOWN] = KEYS_DOWN,
        [BTN_IDX_A] = KEYS_O,       [BTN_IDX_B] = KEYS_X,         [BTN_IDX_PAUSE] = KEY_START,
    };
    InputRead read = {.quit = false};
    for (uint8_t i = 0; i < BUTTON_COUNT; i++) read.held[i] = (held & keys[i]) != 0;
    read.system_menu = (held & KEY_SELECT) != 0;
    return read;
}

// Sound: the DSP plays a ring of buffers, and its thread fills each one that finished as it goes. A buffer is two
// ticks of sound, so what sfx() starts is heard within a few frames.
#define AUDIO_BUFFERS 4
#define AUDIO_BUFFER_SAMPLES (SAMPLES_PER_DURATION * 2)
static int16_t* audio_samples;
static ndspWaveBuf audio_waves[AUDIO_BUFFERS];
static LightLock sound_mutex;
static volatile bool audio_wanted;

void sound_lock() {
    LightLock_Lock(&sound_mutex);
}

void sound_unlock() {
    LightLock_Unlock(&sound_mutex);
}

void audio_set_active(bool active) {
    audio_wanted = active;
}

static void audio_refill(void* unused) {
    for (uint8_t i = 0; i < AUDIO_BUFFERS; i++) {
        ndspWaveBuf* wave = &audio_waves[i];
        if (wave->status != NDSP_WBUF_DONE && wave->status != NDSP_WBUF_FREE) continue;
        if (audio_wanted) {
            sound_lock();
            fill_buffer(wave->data_pcm16, AUDIO_BUFFER_SAMPLES);
            sound_unlock();
        } else {
            memset(wave->data_pcm16, 0, AUDIO_BUFFER_SAMPLES * sizeof(int16_t));
        }
        DSP_FlushDataCache(wave->data_pcm16, AUDIO_BUFFER_SAMPLES * sizeof(int16_t));
        ndspChnWaveBufAdd(0, wave);
    }
}

bool init_audio() {
    LightLock_Init(&sound_mutex);
    // ndspInit needs the DSP's firmware, which a 3DS with custom firmware has dumped to sdmc:/3ds/dspfirm.cdc
    Result result = ndspInit();
    if (R_FAILED(result)) {
        printf("no sound: ndspInit failed (%08lx); is sdmc:/3ds/dspfirm.cdc there?\n", result);
        return false;
    }
    ndspSetOutputMode(NDSP_OUTPUT_MONO);
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, SAMPLE_RATE);
    ndspChnSetFormat(0, NDSP_FORMAT_MONO_PCM16);
    float mix[12] = {1.0f, 1.0f};
    ndspChnSetMix(0, mix);
    audio_samples = linearAlloc(AUDIO_BUFFERS * AUDIO_BUFFER_SAMPLES * sizeof(int16_t));
    if (audio_samples == NULL) return false;
    memset(audio_waves, 0, sizeof(audio_waves));
    for (uint8_t i = 0; i < AUDIO_BUFFERS; i++) {
        audio_waves[i].data_pcm16 = &audio_samples[i * AUDIO_BUFFER_SAMPLES];
        audio_waves[i].nsamples = AUDIO_BUFFER_SAMPLES;
        audio_waves[i].status = NDSP_WBUF_FREE;
    }
    audio_refill(NULL);
    ndspSetCallback(audio_refill, NULL);
    return true;
}

// A level of 0 is the darkest the backlight goes, which still shows the screen; brightness is the system's own
// setting, so it's put back as it was when the console quits.
#define BACKLIGHT_DARKEST 0x10
#define BACKLIGHT_BRIGHTEST 0xAC

typedef struct {
    u32 top, bottom;
} Backlight;

static Backlight system_backlight;
static Backlight shown_backlight;
static bool brightness_changed;
static aptHookCookie backlight_cookie;

_Noreturn static void stop_saying(const char* fmt, ...);

// gsp::Lcd is opened for each change rather than held: the HOME Menu hangs the whole console coming up over an
// application that holds a session to it
static void backlight_session_open(void) {
    Result result = gspLcdInit();
    if (R_FAILED(result)) stop_saying("can't set the backlight: gsp::Lcd won't open (%08lx)", result);
}

static Backlight backlight_read(void) {
    backlight_session_open();
    Backlight read;
    GSPLCD_GetBrightness(GSPLCD_SCREEN_TOP, &read.top);
    GSPLCD_GetBrightness(GSPLCD_SCREEN_BOTTOM, &read.bottom);
    gspLcdExit();
    return read;
}

static void backlight_write(Backlight backlight) {
    backlight_session_open();
    GSPLCD_SetBrightnessRaw(GSPLCD_SCREEN_TOP, backlight.top);
    GSPLCD_SetBrightnessRaw(GSPLCD_SCREEN_BOTTOM, backlight.bottom);
    gspLcdExit();
}

// the HOME Menu is shown at the system's brightness, as after quitting, and the game comes back at its own
static void backlight_apt_hook(APT_HookType hook, void* unused) {
    if (hook == APTHOOK_ONSUSPEND) backlight_write(system_backlight);
    if (hook == APTHOOK_ONRESTORE) backlight_write(shown_backlight);
}

void video_set_brightness(uint8_t level) {
    if (!brightness_changed) {
        system_backlight = backlight_read();
        aptHook(&backlight_cookie, backlight_apt_hook, NULL);
    }
    brightness_changed = true;
    u32 raw = BACKLIGHT_DARKEST + (BACKLIGHT_BRIGHTEST - BACKLIGHT_DARKEST) * level / SETTING_LEVEL_MAX;
    shown_backlight = (Backlight){raw, raw};
    backlight_write(shown_backlight);
}

static void brightness_restore(void) {
    if (!brightness_changed) return;
    aptUnhook(&backlight_cookie);
    backlight_write(system_backlight);
}

static bool directory_make(const char* path) {
    if (mkdir(path, 0755) == 0 || errno == EEXIST) return true;
    printf("storage: can't create %s: %s\n", path, strerror(errno));
    return false;
}

bool init_storage() {
    return directory_make("sdmc:/3ds") && directory_make(THREEDS_DIR) && directory_make(THREEDS_CARTDATA_DIR);
}

static void cartdata_path(const CartdataId* id, char* path, size_t size) {
    snprintf(path, size, "%s/%s", THREEDS_CARTDATA_DIR, id->text);
}

bool storage_load_cartdata(const CartdataId* id, uint8_t data[CARTDATA_SIZE]) {
    char path[128];
    cartdata_path(id, path, sizeof(path));
    FILE* f = fopen(path, "rb");
    if (f == NULL) return false;
    size_t got = fread(data, 1, CARTDATA_SIZE, f);
    fclose(f);
    if (got != CARTDATA_SIZE) rt_error("cartdata: %s is %zu bytes, not %d", path, got, CARTDATA_SIZE);
    return true;
}

void storage_save_cartdata(const CartdataId* id, const uint8_t data[CARTDATA_SIZE]) {
    char path[128];
    cartdata_path(id, path, sizeof(path));
    FILE* f = fopen(path, "wb");
    if (f == NULL || fwrite(data, 1, CARTDATA_SIZE, f) != CARTDATA_SIZE) rt_error("cartdata: can't write %s", path);
    fclose(f);
}

bool storage_load_settings(Settings* out) {
    FILE* f = fopen(THREEDS_SETTINGS, "rb");
    if (f == NULL) return false;
    size_t got = fread(out, 1, sizeof(*out), f);
    fclose(f);
    return got == sizeof(*out);
}

void storage_save_settings(const Settings* settings) {
    FILE* f = fopen(THREEDS_SETTINGS, "wb");
    if (f == NULL || fwrite(settings, 1, sizeof(*settings), f) != sizeof(*settings)) {
        rt_error("settings: can't write " THREEDS_SETTINGS);
    }
    fclose(f);
}

uint8_t current_hour() {
    time_t seconds = time(NULL);
    struct tm parts;
    localtime_r(&seconds, &parts);
    return parts.tm_hour;
}

uint8_t current_minute() {
    time_t seconds = time(NULL);
    struct tm parts;
    localtime_r(&seconds, &parts);
    return parts.tm_min;
}

uint8_t wifi_strength() {
    // the system's 0 to 3 bars, which it reports with or without the store's screens
    return osGetWifiStrength();
}

uint8_t battery_left() {
    u8 level;
    if (R_FAILED(PTMU_GetBatteryLevel(&level))) return 0;
    // 0 to 5, 1 being nearly empty
    return level >= 5 ? 3 : level >= 3 ? 2 : level >= 2 ? 1 : 0;
}

// what the console shows when it has to stop: the message on the bottom screen until START is pressed
_Noreturn static void stop_with(const char* fmt, va_list ap) {
    vprintf(fmt, ap);
    printf("\n\npress START to quit\n");
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START) break;
        gspWaitForVBlank();
    }
    brightness_restore();
    exit(1);
}

// A cart's error ends the console, as on the others; here it's shown rather than lost, as abort() shows nothing.
_Noreturn void rt_error(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("runtime error: ");
    stop_with(fmt, ap);
}

_Noreturn static void stop_saying(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    stop_with(fmt, ap);
}


// A loaded cart (native_cart_loaded.c) runs from heap memory the kernel is asked to make runnable, which only
// homebrew the system lets call svcControlProcessMemory can do: Luma3DS gives that to every .3dsx.
#define CART_CODE_PAGE 0x1000
static Handle own_process;

static size_t cart_code_pages(size_t size) {
    return (size + CART_CODE_PAGE - 1) & ~(size_t)(CART_CODE_PAGE - 1);
}

uint8_t* cart_code_alloc(size_t size) {
    uint8_t* memory = memalign(CART_CODE_PAGE, cart_code_pages(size));
    if (memory != NULL) memset(memory, 0, cart_code_pages(size));
    return memory;
}

static void cart_code_protect(uint8_t* memory, size_t size, u32 permissions) {
    // the calls take a real handle, not the pseudo-handle for the process itself
    if (own_process == 0 && R_FAILED(svcDuplicateHandle(&own_process, CUR_PROCESS_HANDLE))) {
        stop_saying("can't run carts: no handle to this process");
    }
    Result result = svcControlProcessMemory(own_process, (u32)memory, 0, cart_code_pages(size), MEMOP_PROT, permissions);
    if (R_FAILED(result)) {
        stop_saying("can't run carts: the system won't let memory be run (%08lx); start this through the "
                    "Homebrew Launcher on Luma3DS", result);
    }
}

// in the kernel, through svcBackdoor: a new cart can land where the last one ran, whose code the instruction cache
// may still hold
static s32 instruction_cache_invalidate(void) {
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 0" : : "r"(0) : "memory");
    return 0;
}

void cart_code_ready(uint8_t* memory, size_t size) {
    cart_code_protect(memory, size, MEMPERM_READ | MEMPERM_WRITE | MEMPERM_EXECUTE);
    svcFlushProcessDataCache(own_process, (u32)memory, cart_code_pages(size));
    svcBackdoor(instruction_cache_invalidate);
}

// only a host's carts carry their functions' names, and a host's carts are for another machine
void cart_code_named(const uint8_t* memory, const CartSymbol* symbols, uint32_t count) {
    stop_saying("a cart for the 3DS carries its functions' names, which only a host's carts do");
}

void cart_code_free(uint8_t* memory, size_t size) {
    cart_code_protect(memory, size, MEMPERM_READ | MEMPERM_WRITE);
    free(memory);
}

// what the console started that outlives the frontend, given back before going back to the HOME Menu
static void threeds_shutdown(void) {
    network_disconnect();
    ndspExit();
    brightness_restore();
    ptmuExit();
}
