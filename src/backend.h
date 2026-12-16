#include <stdbool.h>
#include <stdint.h>
#include "data.h"
// these must be implemented by each specific backend
#ifndef BACKEND_H
#define BACKEND_H
bool init_video();
void video_close();
void draw_hud();
void gfx_flip();
void delay(uint16_t ms);
// The controls as the hardware has them at one read. What the cart sees, and which buttons are newly pressed, is the
// engine's to work out: a cart can poke the buttons it sees at 0x5f4c, and that mustn't change what the next read
// takes as already held.
typedef struct {
    bool quit;
    bool held[BUTTON_COUNT];
    // the console's own menu button, select on the device: it opens the pause menu even when the cart has taken the
    // pause button for itself, and no cart sees it
    bool system_menu;
} InputRead;
InputRead handle_input(void);
uint32_t now(); // in millis
bool init_audio();
// sound only plays while a cart runs; the menu stays silent
void audio_set_active(bool active);
// held by the game while it changes what plays, and around fill_buffer by the audio output
void sound_lock();
void sound_unlock();
bool init_platform();

#if defined(ESP_BACKEND)
// what the display task on the other core has done since boot: each frame it converts the snapshot gfx_flip took
// to RGB565 a strip at a time and sends it over SPI, until it gives the snapshot back
typedef struct {
    uint32_t frames;
    // frames converted pixel by pixel, for a screen mode or the devkit mouse's pointer
    uint32_t per_pixel_frames;
    uint64_t convert_us;
    uint64_t spi_wait_us;
    uint64_t busy_us;
} DisplayTotals;
#endif
// The game task's clocks for the frame report, in microseconds since boot. Only the ESP can tell how much of that
// the task spent running; a host's operating system schedules it among its own processes, so there's no cpu_us.
typedef struct {
    uint64_t wall_us;
#if defined(ESP_BACKEND)
    // time the task held a CPU, stalls on memory included, but not time it was blocked or preempted
    uint64_t cpu_us;
    // time it was blocked in gfx_flip until the display task gave back the snapshot
    uint64_t display_wait_us;
    // time it slept in delay() pacing frames
    uint64_t sleep_us;
    DisplayTotals display;
    // the task's core's cycle count and its two performance counters (the debug console's "counters"); a stamp
    // holds the 32-bit registers, which wrap, and a sum of the differences can outgrow them
    uint64_t cycles;
    uint64_t events[2];
#endif
} TaskTime;
TaskTime task_time(void);
#if defined(ESP_BACKEND)
// a cart's start, from stopping the cart before it to its _init returning: the debug console's profiler, armed with
// "prof init", records only that
void profile_cart_starting(void);
void profile_cart_started(void);
// what the CPU clock is for: the menu (and the console's work while it shows) or a game
typedef enum { CPU_CLOCK_MENU, CPU_CLOCK_GAME } CpuClockUse;
void cpu_clock_use(CpuClockUse use);
#endif
// whether the main loop times its frames for the report (the ESP's console "perf on", PICOPICO_PERF=1 on the PC)
typedef enum { FRAME_TIMING_OFF, FRAME_TIMING_ON } FrameTiming;
FrameTiming frame_timing(void);

#define CARTDATA_SIZE 256
#define CARTDATA_ID_MAX 64
// a cart's name for its saved data, as cartdata() takes it; NUL-terminated
typedef struct {
    char text[CARTDATA_ID_MAX + 1];
} CartdataId;
bool init_storage();

// the pause menu's settings, each a level from 0 to SETTING_LEVEL_MAX
#define SETTING_LEVEL_MAX 10
typedef struct {
    uint8_t volume;
    uint8_t brightness;
} Settings;
bool storage_load_settings(Settings* out);
void storage_save_settings(const Settings* settings);
// screens without a dimmable backlight ignore it
void video_set_brightness(uint8_t level);
// whether the cart had saved data, which then fills data
bool storage_load_cartdata(const CartdataId* id, uint8_t data[CARTDATA_SIZE]);
void storage_save_cartdata(const CartdataId* id, const uint8_t data[CARTDATA_SIZE]);

// Games to download, on backends with a network: a catalogue of games built for this firmware, listed by name a
// page at a time, and the network setup that leads to it. A game is one cart, or several that load() each other,
// which install and go together. Backends without one have nothing to offer (STORE_UNSUPPORTED).
#define STORE_ID_MAX 32
#define STORE_NAME_MAX 32
#define STORE_AUTHOR_MAX 32
#define STORE_VERSION_MAX 32
// pages are reached through links the catalogue gives, relative to its directory
#define STORE_LINK_MAX 64
// a cover is the game's first cart's label at the size the menu shows it, two pixels to a byte
#define STORE_COVER_SIZE 128
#define STORE_COVER_BYTES (STORE_COVER_SIZE * STORE_COVER_SIZE / 2)
typedef struct {
    char id[STORE_ID_MAX + 1];
    uint32_t size;
    // the part of the file mapped to run it, which bounds where in the partition it can go
    uint32_t image_size;
    uint32_t crc32;
} StoreCart;
typedef struct {
    // the id of the cart the game starts from, its entry
    char id[STORE_ID_MAX + 1];
    // as the menu shows the game once it's installed (CartAssets)
    char name[STORE_NAME_MAX + 1];
    char author[STORE_AUTHOR_MAX + 1];
    char version[STORE_VERSION_MAX + 1];
    // all its carts' files together
    uint32_t size;
    // NULL for a game without a label; the page it came with owns it
    uint8_t* cover;
    // in the order they install: the parts, then the entry, so the game is there only once all of it is
    StoreCart* carts;
    uint8_t cart_count;
} StoreGame;
typedef enum {
    STORE_READY,
    STORE_UNSUPPORTED,
    STORE_NO_NETWORK,
    STORE_CONNECTING,
    STORE_CANCELLED,
    STORE_NETWORK_NOT_FOUND,
    STORE_WRONG_PASSWORD,
    STORE_NO_ADDRESS,
    STORE_UNREACHABLE,
    STORE_NO_CATALOGUE,
    STORE_NO_SERVER,
    STORE_NOT_SERVED,
    STORE_FAILED
} StoreState;
typedef struct {
    StoreState state;
    uint16_t count;
    char first[STORE_LINK_MAX + 1];
} StoreIndex;
typedef struct {
    StoreState state;
    // the neighbouring pages, empty at either end
    char prev[STORE_LINK_MAX + 1];
    char next[STORE_LINK_MAX + 1];
    StoreGame* games;
    uint8_t count;
} StorePage;
bool store_supported(void);
// joining the saved network: begin starts it, poll says how it goes, both STORE_CONNECTING until it's done
StoreState store_connect_begin(void);
StoreState store_connect_poll(void);
// these need the network joined
StoreIndex store_index(void);
// the games, their carts and covers are the caller's to free with store_page_free
StorePage store_page(const char* link);
void store_page_free(StorePage* page);
// whether the game is installed (its entry is), and if so whether every cart of it is the file the catalogue has
typedef enum { INSTALLED_NONE, INSTALLED_CURRENT, INSTALLED_OUTDATED } InstalledState;
InstalledState store_installed(const StoreGame* game);
// whether the game's carts have a place in the free space; an update needs room for each new one beside the old
bool store_fits(const StoreGame* game);
// downloads and installs a game, all of it or none; NULL when it worked, else why not
const char* store_install(const StoreGame* game, void (*progress)(uint32_t done, uint32_t total));
// removes every cart of the game
const char* store_remove(const char* game);
typedef struct {
    uint32_t used, total;
} StoreSpace;
StoreSpace store_space(void);
// the network the console joins, or NULL when none is set
const char* store_network_name(void);
// How network setup goes: a phone joins an access point the console makes and opens a page on it, which saves the
// setup later, or the console asks for it on its own screens, which is over by the time setup begins returns.
typedef enum { SETUP_FROM_PHONE, SETUP_ON_CONSOLE } SetupWay;
typedef struct {
    SetupWay way;
    // the access point and the page's address, for SETUP_FROM_PHONE
    const char* network;
    const char* page;
} NetworkSetup;
NetworkSetup store_setup_begin(void);
bool store_setup_saved(void);
// turns the radio off, ending a connection or setup
void store_offline(void);

uint8_t current_hour();
uint8_t current_minute();
uint8_t wifi_strength();
uint8_t battery_left();

#endif
