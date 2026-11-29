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

uint8_t current_hour();
uint8_t current_minute();
uint8_t wifi_strength();
uint8_t battery_left();

#endif
