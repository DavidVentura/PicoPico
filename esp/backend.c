#include "cores.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
//#include "st7789.c"
#include "ili9340.c"
#include "esp_attr.h"
#if CONFIG_AUDIO_PDM_SPEAKER
#include "driver/i2s_pdm.h"
#include "esp_rom_gpio.h"
#include "hal/i2s_periph.h"
#include "soc/gpio_sig_map.h"
#elif CONFIG_AUDIO_I2S_AMPLIFIER
#include "driver/i2s_std.h"
#endif
#include "driver/ledc.h"
#include "data.h"
#include "engine.c"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_wifi.h"
#include <time.h>
#include "miniz.h"
#include "cpu_clock.c"

// TX channel to the MAX98357 amp; MCLK stays unused, the amp derives its clock from BCLK
static i2s_chan_handle_t audio_tx;

// The game keeps drawing into the 4-bit frontbuffer while the previous frame is still being sent, so
// gfx_flip hands put_buffer a snapshot of it (and of the palette, which carts can change between frames).
// put_buffer converts the snapshot to RGB565 one strip at a time, preparing the next strip while the
// current one is clocked out over DMA; a full-frame RGB565 buffer would be 32KB of DMA-capable RAM.
#define STRIP_LINES 16
#define STRIP_BYTES (CONFIG_WIDTH * STRIP_LINES * 2)
static palidx_t frame_snapshot[sizeof(frontbuffer)];
static color_t palette_snapshot[16];
static Presentation presentation_snapshot;
static uint8_t* strips[2];
static SemaphoreHandle_t snapshot_free;
static SemaphoreHandle_t snapshot_ready;
// put_buffer streams frames from its own task; HUD drawing must not interleave SPI commands with it
static SemaphoreHandle_t display_lock;
uint32_t bytesTX = 0;
// static uint16_t backbuffer[SCREEN_WIDTH*SCREEN_HEIGHT];


//static inline void put_pixel(uint8_t x, uint8_t y, const uint8_t* p);
void put_buffer();

void video_close(){
}

// The frame report's clocks (task_time): the game task's own, which only it touches, and the display task's, which
// it publishes once a frame under the lock
static uint64_t game_display_wait_us;
static uint64_t game_sleep_us;
static DisplayTotals display_totals;
static portMUX_TYPE display_totals_mux = portMUX_INITIALIZER_UNLOCKED;

// a screen mode or the pointer moves pixels about, so those frames are converted one pixel at a time; scanline
// palettes only change the colors from row to row
typedef enum { CONVERT_PACKED, CONVERT_PACKED_SCANLINES, CONVERT_PER_PIXEL } ConvertPath;

void gfx_flip() {
    // memcpy(backbuffer, frontbuffer, sizeof(frontbuffer));
    // Flip endianness
    // put_buffer();

    cpu_clock_frame();
    int64_t wait_start = esp_timer_get_time();
    xSemaphoreTake(snapshot_free, portMAX_DELAY);
    game_display_wait_us += esp_timer_get_time() - wait_start;
    memcpy(frame_snapshot, frontbuffer, sizeof(frame_snapshot));
    memcpy(palette_snapshot, palette, sizeof(palette_snapshot));
    presentation_snapshot = presentation_now();
    xSemaphoreGive(snapshot_ready);
}

static inline __attribute__((always_inline)) void convert_row(const palidx_t* row, uint8_t* out, const color_t* colors) {
    for(uint8_t x=0; x<SCREEN_WIDTH/2; x++) {
        // even pixels are in the low nibble; the panel takes RGB565 big-endian
        color_t left = colors[row[x] & 0x0f];
        color_t right = colors[row[x] >> 4];
        out[x*4  ] = left >> 8;
        out[x*4+1] = left & 0xFF;
        out[x*4+2] = right >> 8;
        out[x*4+3] = right & 0xFF;
    }
}

static void convert_strip(uint8_t* strip, uint8_t first_line, ConvertPath path) {
    if (path == CONVERT_PER_PIXEL) {
        for (uint8_t y = 0; y < STRIP_LINES; y++) {
            uint8_t* out = &strip[y * SCREEN_WIDTH * 2];
            for (uint8_t x = 0; x < SCREEN_WIDTH; x++) {
                color_t c = shown_color(frame_snapshot, &presentation_snapshot, palette_snapshot, x, first_line + y);
                out[x * 2] = c >> 8;
                out[x * 2 + 1] = c & 0xFF;
            }
        }
        return;
    }
    if (path == CONVERT_PACKED_SCANLINES) {
        for (uint8_t y = 0; y < STRIP_LINES; y++) {
            color_t scratch[16];
            const color_t* colors = row_colors(&presentation_snapshot.scanlines, palette_snapshot, first_line + y, scratch);
            convert_row(&frame_snapshot[(first_line + y) * SCREEN_WIDTH / 2], &strip[y * SCREEN_WIDTH * 2], colors);
        }
        return;
    }
    for(uint8_t y=0; y<STRIP_LINES; y++) {
        convert_row(&frame_snapshot[(first_line+y)*SCREEN_WIDTH/2], &strip[y*SCREEN_WIDTH*2], palette_snapshot);
    }
}

// The scheduler's tick is 10 ms, so vTaskDelay would round a frame's 29 ms of slack down to 20 and run the cart
// fast; a one-shot timer wakes the game's task when the time is up instead. Only the game's task sleeps here.
static esp_timer_handle_t delay_timer;
static TaskHandle_t delay_waiter;

static void delay_wake(void* arg) {
    xTaskNotifyGive(delay_waiter);
}

void delay(uint16_t ms) {
    int64_t start = esp_timer_get_time();
    delay_waiter = xTaskGetCurrentTaskHandle();
    ESP_ERROR_CHECK(esp_timer_start_once(delay_timer, (uint64_t)ms * 1000));
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    uint64_t slept_us = esp_timer_get_time() - start;
    game_sleep_us += slept_us;
    cpu_clock_slept((uint64_t)ms * 1000, slept_us);
}
// The game task changes what plays from the other core; the mutex keeps it between two rendered chunks.
// Rendering a couple of ticks at a time holds it briefly and keeps sfx() latency down to about the DMA ring.
static SemaphoreHandle_t sound_mutex;
// stereo frames, the same sample on both sides: the ESP32's 16-bit mono PDM mode takes the samples out of
// order, which folds the sound around half the sample rate
#define AUDIO_FRAMES (SAMPLES_PER_DURATION * 2)
static int16_t audiobuf[AUDIO_FRAMES * 2];

void sound_lock() {
    xSemaphoreTake(sound_mutex, portMAX_DELAY);
}

void sound_unlock() {
    xSemaphoreGive(sound_mutex);
}

// what the engine wants (sound while a cart runs); the audio task switches between writes, so a write never
// meets a disabled channel
static volatile bool audio_wanted;
static bool audio_on;

void audio_set_active(bool active) {
    audio_wanted = active;
}

// How the speaker is driven; the debug console can change it while sound plays, to compare by ear.
// The pins drive the coil directly, so these trade loudness against noise.
typedef struct {
    // samples scaled down by 2^shift
    uint8_t shift;
#if CONFIG_AUDIO_PDM_SPEAKER
    gpio_drive_cap_t drive;
#endif
} SpeakerTuning;

// a pure sine in place of the cart's sound, to judge the speaker path apart from the synthesis; 0 is off
static volatile uint16_t speaker_tone_hz;
// how often the DMA ran out of samples, each one a gap in the sound
static volatile uint32_t speaker_underruns;

static IRAM_ATTR bool speaker_underrun(i2s_chan_handle_t handle, i2s_event_data_t* event, void* ctx) {
    speaker_underruns++;
    return false;
}

static void speaker_tone(int16_t* out, size_t samples, uint16_t hz) {
    // in turns, the whole 32 bits a turn, so it wraps by itself
    static uint32_t phase;
    uint32_t step = (uint32_t)(((uint64_t)hz << 32) / SAMPLE_RATE);
    for (size_t i = 0; i < samples; i++) {
        // pico-8's sin points down, which a sound can't tell
        out[i] = (int16_t)(((int64_t)fix32_sin(fix32_from_bits((int32_t)(phase >> 16))).bits * INT16_MAX) >> 16);
        phase += step;
    }
}

#if CONFIG_AUDIO_PDM_SPEAKER
static SpeakerTuning speaker_tuning = {.shift = 0, .drive = GPIO_DRIVE_CAP_2};
#else
static SpeakerTuning speaker_tuning = {.shift = 0};
#endif
// set by the console; the audio task applies it between writes
static volatile bool speaker_retune;
static portMUX_TYPE speaker_tuning_mux = portMUX_INITIALIZER_UNLOCKED;

void speaker_tune(SpeakerTuning tuning) {
    portENTER_CRITICAL(&speaker_tuning_mux);
    speaker_tuning = tuning;
    speaker_retune = true;
    portEXIT_CRITICAL(&speaker_tuning_mux);
}

SpeakerTuning speaker_current_tuning(void) {
    portENTER_CRITICAL(&speaker_tuning_mux);
    SpeakerTuning t = speaker_tuning;
    portEXIT_CRITICAL(&speaker_tuning_mux);
    return t;
}

static void speaker_apply(SpeakerTuning tuning) {
#if CONFIG_AUDIO_PDM_SPEAKER
    gpio_set_drive_capability(CONFIG_GPIO_SPEAKER, tuning.drive);
    gpio_set_drive_capability(CONFIG_GPIO_SPEAKER_INVERTED, tuning.drive);
#endif
}

void* bulk_alloc(size_t size) {
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
}

// the decompressor's state alone is 11KB, more than callers' stacks have
bool inflate_exact(const uint8_t* packed, size_t packed_len, uint8_t* out, size_t len) {
    tinfl_decompressor* inflater = heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM);
    assert(inflater != NULL);
    tinfl_init(inflater);
    size_t in = packed_len, inflated = len;
    tinfl_status status = tinfl_decompress(inflater, packed, &in, out, out, &inflated,
                                           TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    free(inflater);
    return status == TINFL_STATUS_DONE && inflated == len;
}

#include "network.c"
#include "catalogue.c"
#include "store.c"
#include "crash_record.c"
#include "debug_console.c"

#if CONFIG_AUDIO_PDM_SPEAKER
static void speaker_pin(gpio_num_t pin, bool inverted, bool playing) {
    if (playing) {
        esp_rom_gpio_connect_out_signal(pin, i2s_periph_signal[0].data_out_sig, inverted, false);
        return;
    }
    // idle pins are plain outputs held low: no hiss, and no current through the speaker
    esp_rom_gpio_connect_out_signal(pin, SIG_GPIO_OUT_IDX, false, false);
    gpio_set_level(pin, 0);
}

// The channel itself never stops: on the ESP32, PDM output stays silent after the channel is disabled and enabled
// again. Idle, it plays silence to pins that are disconnected from it.
static void speaker_switch(bool playing) {
    speaker_pin(CONFIG_GPIO_SPEAKER, false, playing);
    speaker_pin(CONFIG_GPIO_SPEAKER_INVERTED, true, playing);
    audio_on = playing;
}
#elif CONFIG_AUDIO_I2S_AMPLIFIER
// The channel keeps playing silence while idle, as on the PDM speaker; the amplifier is shut down instead, which
// keeps its hiss and current off.
static void speaker_switch(bool playing) {
    gpio_set_level(CONFIG_GPIO_AMP_ENABLE, playing);
    audio_on = playing;
}
#endif

void i2sTask(void* arg) {
    size_t bytes_out;
    SpeakerTuning applied = speaker_current_tuning();
    while (true) {
        if (audio_wanted != audio_on) speaker_switch(audio_wanted);
        if (speaker_retune) {
            speaker_retune = false;
            SpeakerTuning wanted = speaker_current_tuning();
            speaker_apply(wanted);
            applied = wanted;
        }
        uint16_t tone = speaker_tone_hz;
        if (!audio_on) {
            memset(audiobuf, 0, sizeof(audiobuf));
        } else if (tone != 0) {
            speaker_tone(audiobuf, AUDIO_FRAMES, tone);
        } else {
            sound_lock();
            fill_buffer(audiobuf, AUDIO_FRAMES);
            sound_unlock();
        }
        // spread the mono samples into frames from the end, so none is overwritten before it's copied
        for (size_t i = AUDIO_FRAMES; i-- > 0;) {
            int16_t sample = audiobuf[i] >> applied.shift;
            audiobuf[2 * i] = sample;
            audiobuf[2 * i + 1] = sample;
        }
        // blocks until the DMA ring has room, which paces synthesis to the sample rate
        ESP_ERROR_CHECK(i2s_channel_write(audio_tx, audiobuf, sizeof(audiobuf), &bytes_out, portMAX_DELAY));
    }
}


// Cart data lives in NVS, one blob per cart. NVS keys are at most 15 characters and cart ids up to 64, so the
// key is a hash of the id, and the blob carries the whole id to tell two ids with the same hash apart.
#define CARTDATA_PARTITION "saves"
#define CARTDATA_NAMESPACE "cartdata"

typedef struct {
    CartdataId id;
    uint8_t data[CARTDATA_SIZE];
} CartdataBlob;

typedef struct {
    char text[NVS_KEY_NAME_MAX_SIZE];
} CartdataKey;

static CartdataKey cartdata_key(const CartdataId* id) {
    uint32_t hash = 2166136261u;
    for (const char* c = id->text; *c; c++) hash = (hash ^ (uint8_t)*c) * 16777619u;
    CartdataKey key;
    snprintf(key.text, sizeof(key.text), "c%08lx", (unsigned long)hash);
    return key;
}

// The backlight's share of full brightness at a level. Perceived brightness goes about with the logarithm of
// luminance, so each level is the same factor brighter than the one below it, from BACKLIGHT_DIMMEST at the lowest
// level up to full; a linear share made the low levels big jumps and the top ones hard to tell apart.
#define BACKLIGHT_DIMMEST 0.02f
#define BACKLIGHT_RESOLUTION LEDC_TIMER_13_BIT

static float backlight_share(uint8_t level) {
    return powf(BACKLIGHT_DIMMEST, (float)(SETTING_LEVEL_MAX - level) / (SETTING_LEVEL_MAX - BRIGHTNESS_MIN));
}

void video_set_brightness(uint8_t level) {
    const uint32_t full = 1 << BACKLIGHT_RESOLUTION;
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, lroundf(full * backlight_share(level))));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0));
}

// the console's settings, in their own namespace
#define SETTINGS_NAMESPACE "picopico"
#define SETTINGS_KEY "settings2"
// settings saved while a brightness level was a linear share of full, level / SETTING_LEVEL_MAX; they move to
// SETTINGS_KEY once, at the perceptual level nearest that share, so the screen comes back as bright as it was
#define SETTINGS_KEY_LINEAR_BACKLIGHT "settings"

static bool settings_blob_read(nvs_handle_t nvs, const char* key, Settings* out) {
    size_t len = sizeof(*out);
    esp_err_t err = nvs_get_blob(nvs, key, out, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) return false;
    ESP_ERROR_CHECK(err);
    return len == sizeof(*out);
}

static uint8_t backlight_level_from_linear(uint8_t linear) {
    // out of range, settings_load rejects it either way
    if (linear < BRIGHTNESS_MIN || linear > SETTING_LEVEL_MAX) return linear;
    float share = (float)linear / SETTING_LEVEL_MAX;
    uint8_t nearest = BRIGHTNESS_MIN;
    for (uint8_t level = BRIGHTNESS_MIN; level <= SETTING_LEVEL_MAX; level++) {
        if (fabsf(logf(backlight_share(level) / share)) < fabsf(logf(backlight_share(nearest) / share))) nearest = level;
    }
    return nearest;
}

bool storage_load_settings(Settings* out) {
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &nvs);
    ESP_ERROR_CHECK(err);
    if (settings_blob_read(nvs, SETTINGS_KEY, out)) {
        nvs_close(nvs);
        return true;
    }
    bool linear = settings_blob_read(nvs, SETTINGS_KEY_LINEAR_BACKLIGHT, out);
    if (!linear) {
        nvs_close(nvs);
        return false;
    }
    out->brightness = backlight_level_from_linear(out->brightness);
    ESP_ERROR_CHECK(nvs_set_blob(nvs, SETTINGS_KEY, out, sizeof(*out)));
    ESP_ERROR_CHECK(nvs_erase_key(nvs, SETTINGS_KEY_LINEAR_BACKLIGHT));
    ESP_ERROR_CHECK(nvs_commit(nvs));
    nvs_close(nvs);
    return true;
}

void storage_save_settings(const Settings* settings) {
    nvs_handle_t nvs;
    ESP_ERROR_CHECK(nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &nvs));
    ESP_ERROR_CHECK(nvs_set_blob(nvs, SETTINGS_KEY, settings, sizeof(*settings)));
    ESP_ERROR_CHECK(nvs_commit(nvs));
    nvs_close(nvs);
}

// a partition from another NVS version, or one without free pages, has to be erased before it can be used
static void init_nvs_partition(const char* label) {
    esp_err_t err = nvs_flash_init_partition(label);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase_partition(label));
        err = nvs_flash_init_partition(label);
    }
    ESP_ERROR_CHECK(err);
}

bool init_storage() {
    init_nvs_partition(NVS_DEFAULT_PART_NAME);
    init_nvs_partition(CARTDATA_PARTITION);
    return true;
}

bool storage_load_cartdata(const CartdataId* id, uint8_t data[CARTDATA_SIZE]) {
    nvs_handle_t nvs;
    esp_err_t err = nvs_open_from_partition(CARTDATA_PARTITION, CARTDATA_NAMESPACE, NVS_READONLY, &nvs);
    // the namespace only exists once something was saved
    if (err == ESP_ERR_NVS_NOT_FOUND) return false;
    ESP_ERROR_CHECK(err);
    CartdataKey key = cartdata_key(id);
    static CartdataBlob blob;
    size_t len = sizeof(blob);
    err = nvs_get_blob(nvs, key.text, &blob, &len);
    nvs_close(nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) return false;
    ESP_ERROR_CHECK(err);
    assert(len == sizeof(blob));
    if (strcmp(blob.id.text, id->text) != 0) rt_error("cartdata: '%s' and '%s' share a storage key", id->text, blob.id.text);
    memcpy(data, blob.data, CARTDATA_SIZE);
    return true;
}

void storage_save_cartdata(const CartdataId* id, const uint8_t data[CARTDATA_SIZE]) {
    nvs_handle_t nvs;
    ESP_ERROR_CHECK(nvs_open_from_partition(CARTDATA_PARTITION, CARTDATA_NAMESPACE, NVS_READWRITE, &nvs));
    static CartdataBlob blob;
    blob.id = *id;
    memcpy(blob.data, data, CARTDATA_SIZE);
    esp_err_t err = nvs_set_blob(nvs, cartdata_key(id).text, &blob, sizeof(blob));
    if (err == ESP_ERR_NVS_NOT_ENOUGH_SPACE) {
        nvs_close(nvs);
        rt_error("cartdata: no room left to save '%s', every cart's saves together fill the saves partition", id->text);
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(nvs_commit(nvs));
    nvs_close(nvs);
}

bool init_platform() {
    const esp_timer_create_args_t delay_args = {.callback = delay_wake, .name = "delay"};
    ESP_ERROR_CHECK(esp_timer_create(&delay_args, &delay_timer));
    cpu_clock_init();
    /*
    esp_bluedroid_disable();
    esp_bluedroid_deinit();
    esp_bt_controller_disable();
    esp_bt_controller_deinit();
    */
    return true;
}
bool init_audio() {
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    // more than one DMA buffer, otherwise playback stutters while the next one is synthesized
    chan_cfg.dma_desc_num = SAMPLES_PER_BUFFER;
    chan_cfg.dma_frame_num = SAMPLES_PER_DURATION;
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &audio_tx, NULL));

#if CONFIG_AUDIO_PDM_SPEAKER
    // PDM straight into the speaker: the pin's 1-bit density is the waveform, and the speaker's own inertia
    // does the filtering; no clock pin is needed
    i2s_pdm_tx_clk_config_t clk_cfg = I2S_PDM_TX_CLK_DEFAULT_CONFIG(SAMPLE_RATE);
    // the audio PLL makes the bit clock exactly; from the default source, which divides 160MHz fractionally, the
    // speaker played no recognizable tone
    clk_cfg.clk_src = I2S_CLK_SRC_APLL;
    i2s_pdm_tx_config_t pdm_cfg = {
        .clk_cfg = clk_cfg,
        .slot_cfg = I2S_PDM_TX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.clk = I2S_GPIO_UNUSED, .dout = CONFIG_GPIO_SPEAKER},
    };
    ESP_ERROR_CHECK(i2s_channel_init_pdm_tx_mode(audio_tx, &pdm_cfg));
    i2s_event_callbacks_t events = {.on_send_q_ovf = speaker_underrun};
    ESP_ERROR_CHECK(i2s_channel_register_event_callback(audio_tx, &events, NULL));
    // the other side of the speaker carries the inverted signal through the GPIO matrix; gpio_config also moves
    // the pin off its boot IO_MUX function (GPIO14 starts as JTAG MTMS), which gpio_set_direction does not
    gpio_config_t speaker = {
        .pin_bit_mask = (1ULL << CONFIG_GPIO_SPEAKER) | (1ULL << CONFIG_GPIO_SPEAKER_INVERTED),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&speaker));
    // no series resistors: the weak drive's output resistance is what limits current through the 8 ohm coil
    gpio_set_drive_capability(CONFIG_GPIO_SPEAKER, speaker_tuning.drive);
    gpio_set_drive_capability(CONFIG_GPIO_SPEAKER_INVERTED, speaker_tuning.drive);
    speaker_pin(CONFIG_GPIO_SPEAKER, false, false);
    speaker_pin(CONFIG_GPIO_SPEAKER_INVERTED, true, false);
#elif CONFIG_AUDIO_I2S_AMPLIFIER
    // Philips I2S into the amplifier, which takes its clock from BCLK, so MCLK stays unused. Both sides of each frame
    // carry the same sample, so the side the amplifier is strapped to play doesn't matter.
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = I2S_GPIO_UNUSED, .bclk = CONFIG_GPIO_I2S_BCLK, .ws = CONFIG_GPIO_I2S_WS,
                     .dout = CONFIG_GPIO_I2S_DOUT, .din = I2S_GPIO_UNUSED},
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(audio_tx, &std_cfg));
    i2s_event_callbacks_t events = {.on_send_q_ovf = speaker_underrun};
    ESP_ERROR_CHECK(i2s_channel_register_event_callback(audio_tx, &events, NULL));
    gpio_config_t amplifier = {
        .pin_bit_mask = 1ULL << CONFIG_GPIO_AMP_ENABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&amplifier));
    speaker_switch(false);
#endif
    sound_mutex = xSemaphoreCreateMutex();
    assert(sound_mutex != NULL);
    ESP_ERROR_CHECK(i2s_channel_enable(audio_tx));
    xTaskCreatePinnedToCore(i2sTask, "I2Sout", 4096, NULL, 1 /* prio */, NULL, SYSTEM_CORE);
    return true;
}

void draw_hud() {
    xSemaphoreTake(display_lock, portMAX_DELAY);
    set_window_hud(&dev, SCREEN_WIDTH, HUD_HEIGHT);
    send_buffer(&dev, hud_buffer, sizeof(hud_buffer));
    set_window(&dev);
    xSemaphoreGive(display_lock);
}

bool init_video() {
    spi_master_init(&dev, (gpio_num_t)CONFIG_MOSI_GPIO, (gpio_num_t)CONFIG_SCLK_GPIO, (gpio_num_t)CONFIG_CS_GPIO, (gpio_num_t)CONFIG_DC_GPIO, (gpio_num_t)CONFIG_RESET_GPIO, (gpio_num_t)CONFIG_BL_GPIO);
    lcdInit(&dev, 0x7735, CONFIG_WIDTH, CONFIG_HEIGHT, CONFIG_OFFSETX, CONFIG_OFFSETY);
    set_window(&dev);

    // the backlight at full current is far too bright; PWM dims it, fast enough not to flicker
    ledc_timer_config_t backlight_timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = BACKLIGHT_RESOLUTION,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&backlight_timer));
    ledc_channel_config_t backlight = {
        .gpio_num = CONFIG_GPIO_BACKLIGHT,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        // dark until the settings are loaded
        .duty = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&backlight));

    // the board's button pull-up resistors are not fitted, so the lines float unless the internal pull-ups are on
    const uint64_t buttons = (1ULL << CONFIG_GPIO_LEFT) | (1ULL << CONFIG_GPIO_RIGHT) | (1ULL << CONFIG_GPIO_A) | (1ULL << CONFIG_GPIO_B) |
                             (1ULL << CONFIG_GPIO_UP) | (1ULL << CONFIG_GPIO_DOWN) | (1ULL << CONFIG_GPIO_SELECT) | (1ULL << CONFIG_GPIO_START);
    // the ESP32's input-only GPIO34-39 have no internal pulls; select/start there only work once their external
    // pull-ups are fitted
    const uint64_t input_only = buttons & ~(uint64_t)SOC_GPIO_VALID_OUTPUT_GPIO_MASK;
    gpio_config_t c = {
        .pin_bit_mask = buttons & ~input_only,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&c));

    if (input_only != 0) {
        gpio_config_t unpulled = {
            .pin_bit_mask = input_only,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        ESP_ERROR_CHECK(gpio_config(&unpulled));
    }

    return true;
}

InputRead handle_input(void) {
    int up = gpio_get_level((gpio_num_t)CONFIG_GPIO_UP);
    int down = gpio_get_level((gpio_num_t)CONFIG_GPIO_DOWN);
    int left = gpio_get_level((gpio_num_t)CONFIG_GPIO_LEFT);
    int right = gpio_get_level((gpio_num_t)CONFIG_GPIO_RIGHT);
    int a = gpio_get_level((gpio_num_t)CONFIG_GPIO_A);
    int b = gpio_get_level((gpio_num_t)CONFIG_GPIO_B);
    // printf("left %d, right %d, a %d\n", left, right, a);
    int start = gpio_get_level((gpio_num_t)CONFIG_GPIO_START);
    int select = gpio_get_level((gpio_num_t)CONFIG_GPIO_SELECT);

    // buttons short the line to GND against the pull-ups, so pressed reads 0
    uint8_t remote = debug_console_buttons();
    InputRead read = {.quit = false};
    read.held[BTN_IDX_LEFT] = left == 0;
    read.held[BTN_IDX_RIGHT] = right == 0;
    read.held[BTN_IDX_UP] = up == 0;
    read.held[BTN_IDX_DOWN] = down == 0;
    read.held[BTN_IDX_A] = a == 0;
    read.held[BTN_IDX_B] = b == 0;
    read.held[BTN_IDX_PAUSE] = start == 0;
    for (uint8_t i = 0; i < BUTTON_COUNT; i++) read.held[i] |= remote >> i & 1;
    read.system_menu = select == 0 || (remote >> CONSOLE_SYSTEM_MENU_BIT & 1);
    return read;
}

// The task's running time comes from FreeRTOS's run time stats, kept against esp_timer, which both cores share,
// so the count holds however the scheduler moves the task between cores. Interrupts on the task's core count as
// its time. FreeRTOS adds the running slice to the count only when the task switches out; yielding closes it, so
// the count covers up to now. With no other task of its priority ready on its core, the yield comes straight back.
TaskTime task_time(void) {
    taskYIELD();
    TaskStatus_t status;
    vTaskGetInfo(NULL, &status, pdFALSE, eRunning);
    portENTER_CRITICAL(&display_totals_mux);
    DisplayTotals display = display_totals;
    portEXIT_CRITICAL(&display_totals_mux);
    return (TaskTime){.wall_us = esp_timer_get_time(), .cpu_us = status.ulRunTimeCounter,
                      .display_wait_us = game_display_wait_us, .sleep_us = game_sleep_us, .display = display,
                      .cycles = esp_cpu_get_cycle_count(), .events = {xtensa_perfmon_value(0), xtensa_perfmon_value(1)}};
}

uint32_t now(){
    return (esp_timer_get_time()/1000) & 0xFFFFFFFF;
    //return (esp_timer_get_time()) & 0xFFFFFFFF;
}

void put_buffer(void *pvParameters)
{
    _Static_assert(SCREEN_HEIGHT % STRIP_LINES == 0, "frame must split into whole strips");
    spi_transaction_t transaction;
    while (true) {
        xSemaphoreTake(snapshot_ready, portMAX_DELAY);

        // uint64_t frame_start_time = now();

        int64_t frame_start = esp_timer_get_time();
        const ConsoleArea console = presentation_snapshot.console;
        bool plain = presentation_snapshot.screen_mode == 0 && !presentation_snapshot.pointer && console.x0 >= console.x1;
        ConvertPath path = !plain ? CONVERT_PER_PIXEL
                           : presentation_snapshot.scanlines.mode == SCANLINES_OFF ? CONVERT_PACKED
                                                                                   : CONVERT_PACKED_SCANLINES;
        int64_t convert_us = 0, spi_wait_us = 0;
        xSemaphoreTake(display_lock, portMAX_DELAY);
        send_frame_begin(&dev);
        int64_t t = esp_timer_get_time();
        convert_strip(strips[0], 0, path);
        convert_us += esp_timer_get_time() - t;
        for(uint8_t strip = 0; strip < SCREEN_HEIGHT / STRIP_LINES; strip++) {
            send_frame_queue_strip(&dev, &transaction, strips[strip % 2], STRIP_BYTES);
            if (strip + 1 < SCREEN_HEIGHT / STRIP_LINES) {
                t = esp_timer_get_time();
                convert_strip(strips[(strip + 1) % 2], (strip + 1) * STRIP_LINES, path);
                convert_us += esp_timer_get_time() - t;
            }
            t = esp_timer_get_time();
            send_frame_wait_strip(&dev);
            spi_wait_us += esp_timer_get_time() - t;
        }
        send_frame_end(&dev);
        xSemaphoreGive(display_lock);
        int64_t busy_us = esp_timer_get_time() - frame_start;
        portENTER_CRITICAL(&display_totals_mux);
        display_totals.frames++;
        display_totals.per_pixel_frames += path == CONVERT_PER_PIXEL;
        display_totals.convert_us += convert_us;
        display_totals.spi_wait_us += spi_wait_us;
        display_totals.busy_us += busy_us;
        portEXIT_CRITICAL(&display_totals_mux);
        xSemaphoreGive(snapshot_free);

        // uint64_t frame_end_time = now();
        // int delta = (frame_end_time - frame_start_time);

        //printf("Copying to SPI took: %d\n", delta);
    }
}

uint8_t current_hour() {
    // 0-24h
    time_t rawtime;
    struct tm* timeinfo;

    time(&rawtime);
    timeinfo = localtime ( &rawtime );
    return timeinfo->tm_hour;
}
uint8_t current_minute() {
    // 0-60m
    time_t rawtime;
    struct tm* timeinfo;

    time(&rawtime);
    timeinfo = localtime ( &rawtime );
    return timeinfo->tm_min;
}
uint8_t wifi_strength() {
    // arbitrary 0-3 scale (limited sprites)
    // 0 = off, 1=low, 2=med, 3 = high
    wifi_ap_record_t ap;
    esp_err_t result = esp_wifi_sta_get_ap_info(&ap);
    // wifi is only brought up when needed; until then the radio is off, not an error
    if (result == ESP_ERR_WIFI_NOT_INIT) {
        return 0;
    }
    if (result == ESP_ERR_WIFI_NOT_CONNECT || result == ESP_ERR_WIFI_CONN) {
        return 0;
    }
    ESP_ERROR_CHECK(result);
    // the usual bars: about -55 dBm and up is strong, below about -70 is weak
    if (ap.rssi > -55) return 3;
    if (ap.rssi > -70) return 2;
    return 1;
}
uint8_t battery_left() {
    // arbitrary 0-3 scale
    // 0 = almost empty, 3 = full
    return 3;
}
