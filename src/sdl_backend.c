#include <SDL.h>
#include <time.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <errno.h>
#include "network.h"
#include "backend.h"
#include "game_stack.h"
#ifndef ENGINE
#include "engine.c"
#endif
#include "data.h"
#include "screenshot.c"

//Screen dimension constants

SDL_Window* gWindow = NULL;
SDL_Renderer* gRenderer = NULL;
SDL_Event e;
static uint16_t screenshots_taken;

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

static bool video_open(void)
{
    memset(frontbuffer, 0, sizeof(frontbuffer));

    //Initialize SDL
    if( SDL_Init( SDL_INIT_VIDEO | SDL_INIT_AUDIO ) < 0 )
    {
	printf( "SDL could not initialize! SDL_Error: %s\n", SDL_GetError() );
	return false;
    }
    //Create window
    gWindow = SDL_CreateWindow( "Pico Pico", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, W_SCREEN_WIDTH, W_SCREEN_HEIGHT, SDL_WINDOW_SHOWN );
    if( gWindow == NULL )
    {
	printf( "Window could not be created! SDL_Error: %s\n", SDL_GetError() );
	return false;
    }
    gRenderer = SDL_CreateRenderer( gWindow, -1, 0 );
    if( gRenderer == NULL )
    {
	printf( "Renderer could not be created! SDL Error: %s\n", SDL_GetError() );
	return false;
    }
    SDL_RenderSetLogicalSize(gRenderer, SCREEN_WIDTH, SCREEN_HEIGHT + HUD_HEIGHT);
    SDL_SetRenderDrawColor( gRenderer, 0x00, 0x00, 0x00, 0x00 );
    SDL_RenderClear(gRenderer);
    SDL_SetRenderDrawColor( gRenderer, 0xFF, 0xFF, 0xFF, 0xFF );

    return true;
}

static void video_open_on_host(void* opened) {
    *(bool*)opened = video_open();
}

bool init_video() {
    bool opened;
    host_call(video_open_on_host, &opened);
    return opened;
}

static void video_close_on_host(void* unused)
{
    SDL_DestroyRenderer( gRenderer);
    SDL_DestroyWindow( gWindow );
    gWindow = NULL;
    gRenderer = NULL;

    //Quit SDL subsystems
    SDL_Quit();
}

void video_close() {
    host_call(video_close_on_host, NULL);
}

static void hud_render(void* unused) {
    for(uint8_t y=0; y<HUD_HEIGHT; y++) {
        for(uint8_t x=0; x<SCREEN_WIDTH; x++){
            uint16_t first_byte_pos = x*2+y*SCREEN_WIDTH*2;
            uint8_t msb = hud_buffer[first_byte_pos  ];
            uint8_t lsb = hud_buffer[first_byte_pos+1];
            uint16_t color = (((uint16_t)msb)<<8) | lsb;
            SDL_SetRenderDrawColor(gRenderer, (color >> 11) << 3, ((color >> 5) & 0x3f) << 2, (color & 0x1f) << 3, 0xFF );
            SDL_RenderDrawPoint(gRenderer, x, y);
        }
    }
}

void draw_hud() {
    host_call(hud_render, NULL);
}

static void flip_on_host(void* unused) {
    const Presentation shown = presentation_now();
    for(uint8_t y=0; y<SCREEN_HEIGHT; y++)
        for(uint8_t x=0; x<SCREEN_WIDTH; x++){
            color_t color = shown_color(frontbuffer, &shown, palette, x, y);
            // uint16_t color = 0xffff;
            SDL_SetRenderDrawColor(gRenderer, (color >> 11) << 3, ((color >> 5) & 0x3f) << 2, (color & 0x1f) << 3, 0xFF );
            SDL_RenderDrawPoint(gRenderer, x, y + HUD_HEIGHT);
        }
    hud_render(NULL);
    SDL_RenderPresent(gRenderer);
    SDL_UpdateWindowSurface( gWindow );
}

void gfx_flip() {
    host_call(flip_on_host, NULL);
}

static void delay_on_host(void* ms) {
    SDL_Delay(*(const uint16_t*)ms);
}

void delay(uint16_t ms) {
    host_call(delay_on_host, &ms);
}

static bool events_poll(void) {
    memset(buttons_frame, 0, sizeof(buttons_frame));
    while( SDL_PollEvent( &e ) != 0 )
    {
	//User requests quit
	if( e.type == SDL_QUIT )
	{
	    return true;
	} else if (e.type == SDL_KEYDOWN) {
	    switch( e.key.keysym.sym )
	    {
		case SDLK_LEFT:
		    buttons_frame[BTN_IDX_LEFT] = buttons[BTN_IDX_LEFT] == 0 && buttons_frame[BTN_IDX_LEFT] == 0;
		    buttons[BTN_IDX_LEFT] = 1;
		    break;

		case SDLK_RIGHT:
		    buttons_frame[BTN_IDX_RIGHT] = buttons[BTN_IDX_RIGHT] == 0 && buttons_frame[BTN_IDX_RIGHT] == 0;
		    buttons[BTN_IDX_RIGHT] = 1;
		    break;

		case SDLK_UP:
		    buttons_frame[BTN_IDX_UP] = (buttons[BTN_IDX_UP] == 0 && buttons_frame[BTN_IDX_UP] == 0);
		    buttons[BTN_IDX_UP] = 1;
		    break;

		case SDLK_DOWN:
		    buttons_frame[BTN_IDX_DOWN] = buttons[BTN_IDX_DOWN] == 0 && buttons_frame[BTN_IDX_DOWN] == 0;
		    buttons[BTN_IDX_DOWN] = 1;
		    break;

		case SDLK_z:
		    buttons_frame[BTN_IDX_A] = buttons[BTN_IDX_A] == 0 && buttons_frame[BTN_IDX_A] == 0;
		    buttons[BTN_IDX_A] = 1;
		    break;

		case SDLK_x:
		    buttons_frame[BTN_IDX_B] = buttons[BTN_IDX_B] == 0 && buttons_frame[BTN_IDX_B] == 0;
		    buttons[BTN_IDX_B] = 1;
		    break;

		case SDLK_RETURN:
		    buttons_frame[BTN_IDX_PAUSE] = buttons[BTN_IDX_PAUSE] == 0 && buttons_frame[BTN_IDX_PAUSE] == 0;
		    buttons[BTN_IDX_PAUSE] = 1;
		    break;

		case SDLK_p: {
		    char path[32];
		    snprintf(path, sizeof(path), "screenshot-%u.png", screenshots_taken++);
		    save_screenshot(path, 4);
		    printf("saved %s\n", path);
		    break;
		}

		case SDLK_ESCAPE:
		case SDLK_q:
		    return true;

	    }
	} else if (e.type == SDL_KEYUP) {
	    switch( e.key.keysym.sym )
	    {
		case SDLK_LEFT:
		    buttons[BTN_IDX_LEFT] = 0;
		    buttons_frame[BTN_IDX_LEFT] = 0;
		    break;

		case SDLK_RIGHT:
		    buttons[BTN_IDX_RIGHT] = 0;
		    buttons_frame[BTN_IDX_RIGHT] = 0;
		    break;

		case SDLK_UP:
		    buttons[BTN_IDX_UP] = 0;
		    buttons_frame[BTN_IDX_UP] = 0;
		    break;

		case SDLK_DOWN:
		    buttons[BTN_IDX_DOWN] = 0;
		    buttons_frame[BTN_IDX_DOWN] = 0;
		    break;

		case SDLK_z:
		    buttons[BTN_IDX_A] = 0;
		    buttons_frame[BTN_IDX_A] = 0;
		    break;

		case SDLK_x:
		    buttons[BTN_IDX_B] = 0;
		    buttons_frame[BTN_IDX_B] = 0;
		    break;

		case SDLK_RETURN:
		    buttons[BTN_IDX_PAUSE] = 0;
		    buttons_frame[BTN_IDX_PAUSE] = 0;
		    break;

	    }
	}
    }
    return false;
}

static void input_on_host(void* quit) {
    *(bool*)quit = events_poll();
}

bool handle_input() {
    bool quit;
    host_call(input_on_host, &quit);
    return quit;
}

uint32_t now() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (((long long)tv.tv_sec)*1000)+(tv.tv_usec/1000);
}

static SDL_AudioDeviceID audio_dev;

// SDL holds the device lock while it runs the callback, which is the sound lock fill_buffer needs
void MyAudioCallback(void* userdata, Uint8* stream, int len) {
    fill_buffer((int16_t*)stream, len / sizeof(int16_t));
}

// The game thread's only use of SDL: it holds the lock itself across its changes to what plays, as the board's game
// task takes its own sound lock, and the lock is a mutex, nothing deeper.
void sound_lock() {
    SDL_LockAudioDevice(audio_dev);
}

void sound_unlock() {
    SDL_UnlockAudioDevice(audio_dev);
}

// cart data goes to one file per cart id under the user's data directory
static char cartdata_dir[512];

bool init_storage() {
    const char* home = getenv("HOME");
    if (home == NULL) {
        printf("storage: HOME isn't set\n");
        return false;
    }
    const char* parts[] = {"/.local", "/.local/share", "/.local/share/picopico", "/.local/share/picopico/cartdata"};
    for (uint8_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        snprintf(cartdata_dir, sizeof(cartdata_dir), "%s%s", home, parts[i]);
        if (mkdir(cartdata_dir, 0755) != 0 && errno != EEXIST) {
            printf("storage: can't create %s: %s\n", cartdata_dir, strerror(errno));
            return false;
        }
    }
    return true;
}

static void cartdata_path(const CartdataId* id, char* path, size_t size) {
    snprintf(path, size, "%s/%s", cartdata_dir, id->text);
}

bool storage_load_cartdata(const CartdataId* id, uint8_t data[CARTDATA_SIZE]) {
    char path[600];
    cartdata_path(id, path, sizeof(path));
    FILE* f = fopen(path, "rb");
    if (f == NULL) return false;
    size_t got = fread(data, 1, CARTDATA_SIZE, f);
    fclose(f);
    if (got != CARTDATA_SIZE) rt_error("cartdata: %s is %zu bytes, not %d", path, got, CARTDATA_SIZE);
    return true;
}

void storage_save_cartdata(const CartdataId* id, const uint8_t data[CARTDATA_SIZE]) {
    char path[600];
    cartdata_path(id, path, sizeof(path));
    FILE* f = fopen(path, "wb");
    if (f == NULL || fwrite(data, 1, CARTDATA_SIZE, f) != CARTDATA_SIZE) {
        printf("cartdata: can't write %s\n", path);
        abort();
    }
    fclose(f);
}

bool storage_load_settings(Settings* out) {
    char path[600];
    snprintf(path, sizeof(path), "%s/../settings", cartdata_dir);
    FILE* f = fopen(path, "rb");
    if (f == NULL) return false;
    size_t got = fread(out, 1, sizeof(*out), f);
    fclose(f);
    return got == sizeof(*out);
}

void storage_save_settings(const Settings* settings) {
    char path[600];
    snprintf(path, sizeof(path), "%s/../settings", cartdata_dir);
    FILE* f = fopen(path, "wb");
    if (f == NULL || fwrite(settings, 1, sizeof(*settings), f) != sizeof(*settings)) {
        printf("settings: can't write %s\n", path);
        abort();
    }
    fclose(f);
}

// a desktop window has no backlight of its own
void video_set_brightness(uint8_t level) {}

static void audio_pause_on_host(void* active) {
    SDL_PauseAudioDevice(audio_dev, *(const bool*)active ? 0 : 1);
}

void audio_set_active(bool active) {
    host_call(audio_pause_on_host, &active);
}

static bool audio_open(void) {

    SDL_AudioSpec want, have;

    SDL_memset(&want, 0, sizeof(want)); /* or SDL_zero(want) */
    want.freq = SAMPLE_RATE;
    want.format = AUDIO_S16LSB;
    want.channels = 1;
    want.samples = SAMPLES_PER_DURATION*SAMPLES_PER_BUFFER;
    want.callback = MyAudioCallback;  // you wrote this function elsewhere.
    audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if(audio_dev == 0) {
        printf("Failed to OpenAudioDevice\n");
        return false;
    }

    printf("dev %d\n", audio_dev);
    // paused until a cart starts; see audio_set_active
    SDL_Delay(0);
    return true;
}

static void audio_open_on_host(void* opened) {
    *(bool*)opened = audio_open();
}

bool init_audio() {
    bool opened;
    host_call(audio_open_on_host, &opened);
    return opened;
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
    // arbitrary 0-3 scale
    // 0 = low, 3 = high; the PC's joining is simulated, and full strength when it does
    return network_status() == NETWORK_CONNECTED ? 3 : 0;
}
uint8_t battery_left() {
    // arbitrary 0-3 scale
    // 0 = almost empty, 3 = full
    return 3;
}
