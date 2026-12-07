// The network on a 3DS. The system joins the networks saved in its own settings whenever its wireless is on, so
// there are no credentials here: joining is waiting for the system to be online, and setup is typing in the
// catalogue's address on the system keyboard. Fetching is plain HTTP over the system's sockets (http_get.c).
#include <malloc.h>
#include "http_get.c"

// where the catalogue lives, as the ESP's setup page saves it: a line such as http://192.168.1.10:8008
#define THREEDS_CATALOGUE THREEDS_DIR "/catalogue.txt"
// the socket service's working memory, which it takes over until it's let go
#define SOC_BUFFER_ALIGN 0x1000
#define SOC_BUFFER_SIZE 0x100000

static NetworkState network_state = NETWORK_OFF;
static uint32_t network_deadline;
static u32* soc_buffer;
// libctru counts acInit's callers, so it's given back only by the one that took it
static bool ac_started;
static bool setup_saved;

// what the system says it joined, and before that only that it's the system's to join
bool network_credentials(WifiCredentials* out) {
    *out = (WifiCredentials){0};
    if (network_state != NETWORK_CONNECTED || R_FAILED(ACU_GetSSID(out->ssid))) {
        snprintf(out->ssid, sizeof(out->ssid), "%s", "the system's wi-fi");
    }
    return true;
}

bool network_catalogue_url(char* out, size_t size) {
    FILE* f = fopen(THREEDS_CATALOGUE, "r");
    if (f == NULL) return false;
    bool read = fgets(out, size, f) != NULL;
    fclose(f);
    if (!read) return false;
    out[strcspn(out, "\r\n")] = 0;
    size_t len = strlen(out);
    // the catalogue's files are under it, so a trailing slash would double up
    if (len > 0 && out[len - 1] == '/') out[--len] = 0;
    return len > 0;
}

NetworkState network_status(void) {
    return network_state;
}

void network_disconnect(void) {
    if (soc_buffer != NULL) {
        socExit();
        free(soc_buffer);
        soc_buffer = NULL;
    }
    if (ac_started) acExit();
    ac_started = false;
    network_state = NETWORK_OFF;
}

NetworkState network_connect_begin(uint32_t timeout_ms) {
    if (network_state == NETWORK_CONNECTED || network_state == NETWORK_CONNECTING) return network_state;
    network_disconnect();
    if (R_FAILED(acInit())) return NETWORK_FAILED;
    ac_started = true;
    soc_buffer = memalign(SOC_BUFFER_ALIGN, SOC_BUFFER_SIZE);
    if (soc_buffer == NULL || R_FAILED(socInit(soc_buffer, SOC_BUFFER_SIZE))) {
        free(soc_buffer);
        soc_buffer = NULL;
        network_disconnect();
        return NETWORK_FAILED;
    }
    network_deadline = now() + timeout_ms;
    network_state = NETWORK_CONNECTING;
    return NETWORK_CONNECTING;
}

NetworkState network_connect_poll(void) {
    if (network_state != NETWORK_CONNECTING) return network_state;
    u32 wifi = 0;
    // 0 until the system has joined one of its networks and has an address on it
    if (R_SUCCEEDED(ACU_GetWifiStatus(&wifi)) && wifi != 0 && gethostid() != 0) {
        network_state = NETWORK_CONNECTED;
        return NETWORK_CONNECTED;
    }
    if ((int32_t)(now() - network_deadline) < 0) return NETWORK_CONNECTING;
    // its wireless off, or none of the networks it knows in reach
    network_disconnect();
    return NETWORK_NOT_FOUND;
}

typedef struct {
    void (*progress)(uint32_t got, uint32_t total);
} FetchProgress;

static void fetch_progress(void* context, uint32_t got, uint32_t total) {
    const FetchProgress* p = context;
    if (p->progress) p->progress(got, total);
}

FetchResult network_fetch(const char* url, uint32_t limit, HttpBody* out, void (*progress)(uint32_t got, uint32_t total)) {
    if (network_state != NETWORK_CONNECTED) {
        *out = (HttpBody){0};
        return FETCH_FAILED;
    }
    FetchProgress p = {progress};
    return http_get(url, limit, out, fetch_progress, &p);
}

// The keyboard is the system's own applet, which takes over both screens until it's done; what it gives back is
// saved as the catalogue.
static void catalogue_keyboard(void) {
    char url[CATALOGUE_URL_MAX];
    if (!network_catalogue_url(url, sizeof(url))) snprintf(url, sizeof(url), "http://");
    SwkbdState keyboard;
    swkbdInit(&keyboard, SWKBD_TYPE_WESTERN, 2, CATALOGUE_URL_MAX - 1);
    swkbdSetHintText(&keyboard, "the catalogue, as http://host:port");
    swkbdSetInitialText(&keyboard, url);
    swkbdSetValidation(&keyboard, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
    setup_saved = false;
    if (swkbdInputText(&keyboard, url, sizeof(url)) != SWKBD_BUTTON_CONFIRM) return;
    FILE* f = fopen(THREEDS_CATALOGUE, "w");
    if (f == NULL) return;
    bool written = fprintf(f, "%s\n", url) > 0;
    setup_saved = (fclose(f) == 0) && written;
}

NetworkSetup network_setup_begin(void) {
    network_disconnect();
    network_state = NETWORK_SETUP;
    catalogue_keyboard();
    return (NetworkSetup){.way = SETUP_ON_CONSOLE};
}

bool network_setup_saved(void) {
    return network_state == NETWORK_SETUP && setup_saved;
}
