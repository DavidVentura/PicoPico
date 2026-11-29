#include "freertos/queue.h"
#include "freertos/semphr.h"
//#include "st7789.c"
#include "ili9340.c"
#include "esp_attr.h"
#include "driver/i2s_std.h"
#include "data.h"
#include "engine.c"
#include "esp_timer.h"
#include "debug_console.c"
#include "esp_wifi.h"
#include <time.h>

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
static uint8_t* strips[2];
static SemaphoreHandle_t snapshot_free;
static SemaphoreHandle_t snapshot_ready;
// put_buffer streams frames from its own task; HUD drawing must not interleave SPI commands with it
static SemaphoreHandle_t display_lock;
uint32_t bytesTX = 0;
// static uint16_t backbuffer[SCREEN_WIDTH*SCREEN_HEIGHT];

uint8_t buttons_prev[6] =  {0, 0, 0, 0, 0, 0};

//static inline void put_pixel(uint8_t x, uint8_t y, const uint8_t* p);
void put_buffer();

void video_close(){
}

void gfx_flip() {
    // memcpy(backbuffer, frontbuffer, sizeof(frontbuffer));
    // Flip endianness
    // put_buffer();

    xSemaphoreTake(snapshot_free, portMAX_DELAY);
    memcpy(frame_snapshot, frontbuffer, sizeof(frame_snapshot));
    memcpy(palette_snapshot, palette, sizeof(palette_snapshot));
    xSemaphoreGive(snapshot_ready);
}

static void convert_strip(uint8_t* strip, uint8_t first_line) {
    for(uint8_t y=0; y<STRIP_LINES; y++) {
        const palidx_t* row = &frame_snapshot[(first_line+y)*SCREEN_WIDTH/2];
        uint8_t* out = &strip[y*SCREEN_WIDTH*2];
        for(uint8_t x=0; x<SCREEN_WIDTH/2; x++) {
            // even pixels are in the low nibble; the panel takes RGB565 big-endian
            color_t left = palette_snapshot[row[x] & 0x0f];
            color_t right = palette_snapshot[row[x] >> 4];
            out[x*4  ] = left >> 8;
            out[x*4+1] = left & 0xFF;
            out[x*4+2] = right >> 8;
            out[x*4+3] = right & 0xFF;
        }
    }
}

void delay(uint16_t ms) {
    TickType_t ticks = ms / portTICK_PERIOD_MS;
    vTaskDelay(ticks ? ticks : 1);
}
// The game task changes what plays from the other core; the mutex keeps it between two rendered chunks.
// Rendering a couple of ticks at a time holds it briefly and keeps sfx() latency down to about the DMA ring.
static SemaphoreHandle_t sound_mutex;
static int16_t audiobuf[SAMPLES_PER_DURATION * 2];

void sound_lock() {
    xSemaphoreTake(sound_mutex, portMAX_DELAY);
}

void sound_unlock() {
    xSemaphoreGive(sound_mutex);
}

void i2sTask(void* arg) {
    size_t bytes_out;
    while (true) {
        sound_lock();
        fill_buffer(audiobuf, sizeof(audiobuf) / sizeof(audiobuf[0]));
        sound_unlock();
        // blocks until the DMA ring has room, which paces synthesis to the sample rate
        ESP_ERROR_CHECK(i2s_channel_write(audio_tx, audiobuf, sizeof(audiobuf), &bytes_out, portMAX_DELAY));
    }
}


bool init_platform() {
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

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = CONFIG_GPIO_AUDIO_BCLK,
            .ws = CONFIG_GPIO_AUDIO_WS,
            .dout = CONFIG_GPIO_AUDIO_DATA_OUT,
            .din = I2S_GPIO_UNUSED,
        },
    };
    // pico-8 is mono; the same sample goes to both slots, whichever one the amplifier plays
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(audio_tx, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(audio_tx));
    sound_mutex = xSemaphoreCreateMutex();
    assert(sound_mutex != NULL);
    xTaskCreatePinnedToCore(i2sTask, "I2Sout", 4096, NULL, 1 /* prio */, NULL, 1 /* core id */);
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

    // the board's button pull-up resistors are not fitted, so the lines float unless the internal pull-ups are on
    gpio_config_t c = {
        .pin_bit_mask = (1ULL << CONFIG_GPIO_LEFT) | (1ULL << CONFIG_GPIO_RIGHT) | (1ULL << CONFIG_GPIO_A) | (1ULL << CONFIG_GPIO_B) | (1ULL << CONFIG_GPIO_UP) | (1ULL << CONFIG_GPIO_DOWN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&c));

    // GPIO34-39 have no internal pulls; select/start only work once their external pull-ups are fitted
    gpio_config_t input_only = {
        .pin_bit_mask = (1ULL << CONFIG_GPIO_SELECT) | (1ULL << CONFIG_GPIO_START),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&input_only));

    return true;
}

bool handle_input() {
    int up = gpio_get_level((gpio_num_t)CONFIG_GPIO_UP);
    int down = gpio_get_level((gpio_num_t)CONFIG_GPIO_DOWN);
    int left = gpio_get_level((gpio_num_t)CONFIG_GPIO_LEFT);
    int right = gpio_get_level((gpio_num_t)CONFIG_GPIO_RIGHT);
    int a = gpio_get_level((gpio_num_t)CONFIG_GPIO_A);
    int b = gpio_get_level((gpio_num_t)CONFIG_GPIO_B);
    // printf("left %d, right %d, a %d\n", left, right, a);
    int start = gpio_get_level((gpio_num_t)CONFIG_GPIO_START);
    int select = gpio_get_level((gpio_num_t)CONFIG_GPIO_SELECT);

    buttons_prev[0] = buttons[0];
    buttons_prev[1] = buttons[1];
    buttons_prev[2] = buttons[2];
    buttons_prev[3] = buttons[3];
    buttons_prev[4] = buttons[4];
    buttons_prev[5] = buttons[5];

    // buttons short the line to GND against the pull-ups, so pressed reads 0
    uint8_t remote = debug_console_buttons();
    buttons[BTN_IDX_LEFT] = left == 0 || (remote >> BTN_IDX_LEFT & 1);
    buttons[BTN_IDX_RIGHT] = right == 0 || (remote >> BTN_IDX_RIGHT & 1);
    buttons[BTN_IDX_UP] = up == 0 || (remote >> BTN_IDX_UP & 1);
    buttons[BTN_IDX_DOWN] = down == 0 || (remote >> BTN_IDX_DOWN & 1);
    buttons[BTN_IDX_A] = a == 0 || (remote >> BTN_IDX_A & 1);
    buttons[BTN_IDX_B] = b == 0 || (remote >> BTN_IDX_B & 1);

    buttons_frame[0] = (buttons[0] == 1) && (buttons_prev[0] == 0);
    buttons_frame[1] = (buttons[1] == 1) && (buttons_prev[1] == 0);
    buttons_frame[2] = (buttons[2] == 1) && (buttons_prev[2] == 0);
    buttons_frame[3] = (buttons[3] == 1) && (buttons_prev[3] == 0);
    buttons_frame[4] = (buttons[4] == 1) && (buttons_prev[4] == 0);
    buttons_frame[5] = (buttons[5] == 1) && (buttons_prev[5] == 0);

    // TODO
    return false;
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

        xSemaphoreTake(display_lock, portMAX_DELAY);
        send_frame_begin(&dev);
        convert_strip(strips[0], 0);
        for(uint8_t strip = 0; strip < SCREEN_HEIGHT / STRIP_LINES; strip++) {
            send_frame_queue_strip(&dev, &transaction, strips[strip % 2], STRIP_BYTES);
            if (strip + 1 < SCREEN_HEIGHT / STRIP_LINES) {
                convert_strip(strips[(strip + 1) % 2], (strip + 1) * STRIP_LINES);
            }
            send_frame_wait_strip(&dev);
        }
        send_frame_end(&dev);
        xSemaphoreGive(display_lock);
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
        printf("ded wifi\n");
        return 0;
    }
    ESP_ERROR_CHECK(result);
    printf("rssi %d\n", ap.rssi);
    if (ap.rssi == 0) return 0; // probably bug, too good signal
    // ap.rssi is -127..0
    if (ap.rssi > -10) return 3;
    if (ap.rssi > -30) return 2;
    return 1;
}
uint8_t battery_left() {
    // arbitrary 0-3 scale
    // 0 = almost empty, 3 = full
    return 3;
}
