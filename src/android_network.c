// The network on an Android phone. The phone joins the networks in its own settings, so there are no credentials
// here: joining is waiting for it to have an address on one, and setup is typing in the catalogue's address on its
// keyboard (rawdraw_backend.c's typing), as a 3DS does on its own. Fetching is plain HTTP over its sockets
// (http_get.c), which an app needs the INTERNET permission for.
#include <ifaddrs.h>
#include <netinet/in.h>
#include "http_get.c"

static NetworkState network_state = NETWORK_OFF;
static uint32_t network_deadline;
static bool setup_saved;

// where the catalogue lives, as the ESP's setup page saves it: a line such as http://192.168.1.10:8008
static void catalogue_path(char* out, size_t size) {
    snprintf(out, size, "%s/catalogue.txt", data_dir);
}

bool network_credentials(WifiCredentials* out) {
    *out = (WifiCredentials){0};
    snprintf(out->ssid, sizeof(out->ssid), "%s", "the phone's network");
    return true;
}

bool network_catalogue_url(char* out, size_t size) {
    char path[600];
    catalogue_path(path, sizeof(path));
    FILE* f = fopen(path, "r");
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
    network_state = NETWORK_OFF;
}

NetworkState network_connect_begin(uint32_t timeout_ms) {
    if (network_state == NETWORK_CONNECTED || network_state == NETWORK_CONNECTING) return network_state;
    network_deadline = now() + timeout_ms;
    network_state = NETWORK_CONNECTING;
    return NETWORK_CONNECTING;
}

// An address other than loopback's or a link-local one, which every interface has before it's joined anything. An
// app isn't told interfaces' flags (they all read as down), so it's the addresses that say.
static bool phone_online(void) {
    struct ifaddrs* all;
    if (getifaddrs(&all) != 0) return false;
    bool online = false;
    for (struct ifaddrs* a = all; a != NULL && !online; a = a->ifa_next) {
        if (a->ifa_addr == NULL) continue;
        if (a->ifa_addr->sa_family == AF_INET) {
            uint32_t address = ntohl(((const struct sockaddr_in*)a->ifa_addr)->sin_addr.s_addr);
            online = address >> 24 != 127 && address >> 16 != 0xa9fe;
        }
        if (a->ifa_addr->sa_family == AF_INET6) {
            const struct in6_addr* address = &((const struct sockaddr_in6*)a->ifa_addr)->sin6_addr;
            online = !IN6_IS_ADDR_LOOPBACK(address) && !IN6_IS_ADDR_LINKLOCAL(address);
        }
    }
    freeifaddrs(all);
    return online;
}

NetworkState network_connect_poll(void) {
    if (network_state != NETWORK_CONNECTING) return network_state;
    if (phone_online()) {
        network_state = NETWORK_CONNECTED;
        return NETWORK_CONNECTED;
    }
    if ((int32_t)(now() - network_deadline) < 0) return NETWORK_CONNECTING;
    // wi-fi and mobile data both off, or neither in reach
    network_state = NETWORK_OFF;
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

// The address is typed over a screen of the console's own, the text's end shown when it's longer than the box, until
// it's entered or let go; what's entered is saved as the catalogue.
static void catalogue_typed(void) {
    char url[CATALOGUE_URL_MAX];
    if (!network_catalogue_url(url, sizeof(url))) snprintf(url, sizeof(url), "http://");
    setup_saved = false;
    typing_begin(url);
    const char* text;
    TypingState state;
    while ((state = typing_poll(&text)) == TYPING_ON && !wants_to_quit) {
        size_t len = strlen(text);
        char shown[CONSOLE_LINE_MAX + 1];
        const size_t room = 26;
        snprintf(shown, sizeof(shown), "%s%s", text + (len > room ? len - room : 0), now() / 400 % 2 ? "_" : " ");
        ConsoleLine lines[3] = {console_line("the catalogue's address:", 6), console_line(shown, 7),
                                console_line("enter saves, back cancels", 5)};
        gfx_cls(0);
        console_box(lines, 3, -1);
        frame_present();
    }
    typing_end();
    if (state != TYPING_ENTERED || strlen(text) == 0) return;
    char path[600];
    catalogue_path(path, sizeof(path));
    FILE* f = fopen(path, "w");
    if (f == NULL) return;
    bool written = fprintf(f, "%s\n", text) > 0;
    setup_saved = (fclose(f) == 0) && written;
}

NetworkSetup network_setup_begin(void) {
    network_disconnect();
    network_state = NETWORK_SETUP;
    catalogue_typed();
    return (NetworkSetup){.way = SETUP_ON_CONSOLE};
}

bool network_setup_saved(void) {
    return network_state == NETWORK_SETUP && setup_saved;
}
