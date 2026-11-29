// Headless; each harness provides gfx_flip() and handle_input(). Time is virtual: it only advances when
// the engine delays to pace a frame, so runs are deterministic.
static uint32_t clock_ms;

bool init_video() {
    return 0;
}
void video_close() {}
void draw_hud() {};
// Sound renders in step with the virtual clock, so carts that wait on stat() for the music see it move; a
// harness that wants the samples sets the sink.
static void (*sound_sink)(const int16_t* samples, uint16_t count);
static uint64_t samples_rendered;

void delay(uint16_t ms) {
    clock_ms += ms;
    const uint64_t target = (uint64_t)clock_ms * SAMPLE_RATE / 1000;
    int16_t chunk[1024];
    while (samples_rendered < target) {
        const uint16_t count = MIN(target - samples_rendered, sizeof(chunk) / sizeof(chunk[0]));
        fill_buffer(chunk, count);
        if (sound_sink != NULL) sound_sink(chunk, count);
        samples_rendered += count;
    }
}
uint32_t now() {
    return clock_ms;
}
bool init_audio() {
    return false;
}
// the harnesses are single-threaded: sound renders from delay(), on the game's own thread
void sound_lock() {}
void sound_unlock() {}
bool init_platform() {
    return false;
}

uint8_t current_hour() {
    return 0;
}
uint8_t current_minute() {
    return 0;
}
uint8_t wifi_strength() {
    return 0;
}
uint8_t battery_left() {
    return 0;
}
