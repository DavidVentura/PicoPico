// The console's own settings, changed in the pause menu; they outlive carts and reboots.

typedef enum { SETTING_VOLUME, SETTING_BRIGHTNESS } SettingKind;

// a dim backlight is comfortable on the board's screen; full is blinding
static const Settings SETTINGS_DEFAULT = {.volume = SETTING_LEVEL_MAX, .brightness = 3};
// a screen too dark to read couldn't be brightened again
#define BRIGHTNESS_MIN 1

static Settings settings;
// changes are written once the menu closes, rather than to flash on every press
static bool settings_changed;

static void settings_apply(void) {
    sound_set_volume(settings.volume);
    video_set_brightness(settings.brightness);
}

static bool settings_valid(Settings s) {
    return s.volume <= SETTING_LEVEL_MAX && s.brightness >= BRIGHTNESS_MIN && s.brightness <= SETTING_LEVEL_MAX;
}

void settings_load(void) {
    Settings stored;
    bool found = storage_load_settings(&stored);
    settings = SETTINGS_DEFAULT;
    if (found && settings_valid(stored)) settings = stored;
    // only a damaged flash gets here; the console has to keep booting so it can save valid settings over them
    if (found && !settings_valid(stored)) {
        printf("settings: stored volume %u brightness %u are out of range, using the defaults\n", stored.volume,
               stored.brightness);
    }
    settings_apply();
}

uint8_t setting_level(SettingKind kind) {
    return kind == SETTING_VOLUME ? settings.volume : settings.brightness;
}

void setting_adjust(SettingKind kind, int8_t delta) {
    uint8_t* level = kind == SETTING_VOLUME ? &settings.volume : &settings.brightness;
    int16_t lowest = kind == SETTING_VOLUME ? 0 : BRIGHTNESS_MIN;
    int16_t next = MAX(lowest, MIN(SETTING_LEVEL_MAX, *level + delta));
    if (next == *level) return;
    *level = next;
    settings_changed = true;
    settings_apply();
}

void settings_save(void) {
    if (!settings_changed) return;
    storage_save_settings(&settings);
    settings_changed = false;
}
