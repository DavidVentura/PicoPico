#include <stdint.h>
// these must be implemented by each specific backend
#ifndef BACKEND_H
#define BACKEND_H
bool init_video();
void video_close();
void draw_hud();
void gfx_flip();
void delay(uint16_t ms);
bool handle_input();
uint32_t now(); // in millis
bool init_audio();
// sound only plays while a cart runs; the menu stays silent
void audio_set_active(bool active);
// held by the game while it changes what plays, and around fill_buffer by the audio output
void sound_lock();
void sound_unlock();
bool init_platform();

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

// Carts to download, on backends with a network: a catalogue of carts built for this firmware, and the network
// setup that leads to it. Backends without one have nothing to offer (STORE_UNSUPPORTED).
#define STORE_ID_MAX 32
#define STORE_NAME_MAX 32
typedef struct {
    char id[STORE_ID_MAX + 1];
    char name[STORE_NAME_MAX + 1];
    uint32_t size;
    uint32_t crc32;
    bool has_label;
} StoreCart;
typedef enum { STORE_READY, STORE_UNSUPPORTED, STORE_NO_NETWORK, STORE_UNREACHABLE, STORE_NO_CATALOGUE, STORE_FAILED } StoreState;
typedef struct {
    StoreState state;
    StoreCart* carts;
    uint16_t count;
} StoreCatalogue;
bool store_supported(void);
// connects as needed; the carts are the caller's to free with store_catalogue_free
StoreCatalogue store_catalogue(void);
void store_catalogue_free(StoreCatalogue* catalogue);
// the cart's label, two pixels to a byte; false when it has none or it couldn't be fetched
bool store_label(const StoreCart* cart, uint8_t packed[8192]);
// whether the installed cart with this id is the file the catalogue has
bool store_installed_current(const StoreCart* cart);
// downloads and installs a cart; NULL when it worked, else why not
const char* store_install(const StoreCart* cart, void (*progress)(uint32_t done, uint32_t total));
const char* store_remove(const char* id);
typedef struct {
    uint32_t used, total;
} StoreSpace;
StoreSpace store_space(void);
// the network the console joins, or NULL when none is set
const char* store_network_name(void);
// network setup: the console becomes an access point with this name, serving a page at 192.168.4.1
const char* store_setup_begin(void);
bool store_setup_saved(void);
// turns the radio off, ending a connection or setup
void store_offline(void);

uint8_t current_hour();
uint8_t current_minute();
uint8_t wifi_strength();
uint8_t battery_left();

#endif
