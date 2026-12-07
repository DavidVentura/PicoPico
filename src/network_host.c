// The network on a PC. The PC is already online, so joining is simulated to show every way it can go: PICOPICO_WIFI
// picks the outcome (ok, slow, not-found, wrong-password, no-address, or none for a console never set up; ok when
// unset). Fetching is real, over plain HTTP like the console's, from PICOPICO_CATALOGUE (the catalogue server on
// this machine when unset), slowed to PICOPICO_NET_KBPS (0 for full speed) so downloads take about as long as on
// the console. Setup is simulated too: it saves, as a phone would, a few seconds after it starts, and from then on
// joining works, as if the setup fixed whatever PICOPICO_WIFI said was wrong.
#include "http_get.c"

#define HOST_NETWORK_NAME "simulated wi-fi"
#define HOST_DEFAULT_CATALOGUE "http://127.0.0.1:8008"
// about what the console gets from a server on the local network
#define HOST_DEFAULT_KBPS 300
#define HOST_SETUP_SAVES_MS 4000

typedef enum { JOIN_OK, JOIN_SLOW, JOIN_NOT_FOUND, JOIN_WRONG_PASSWORD, JOIN_NO_ADDRESS, JOIN_NONE } HostJoin;

static NetworkState host_network_state = NETWORK_OFF;
static uint32_t host_join_started, host_setup_started;
static bool host_setup_saved;

static HostJoin host_join(void) {
    if (host_setup_saved) return JOIN_OK;
    const char* wanted = getenv("PICOPICO_WIFI");
    if (wanted == NULL || strcmp(wanted, "ok") == 0) return JOIN_OK;
    if (strcmp(wanted, "slow") == 0) return JOIN_SLOW;
    if (strcmp(wanted, "not-found") == 0) return JOIN_NOT_FOUND;
    if (strcmp(wanted, "wrong-password") == 0) return JOIN_WRONG_PASSWORD;
    if (strcmp(wanted, "no-address") == 0) return JOIN_NO_ADDRESS;
    if (strcmp(wanted, "none") == 0) return JOIN_NONE;
    fprintf(stderr, "PICOPICO_WIFI=%s: expected ok, slow, not-found, wrong-password, no-address or none\n", wanted);
    abort();
}

bool network_credentials(WifiCredentials* out) {
    if (host_join() == JOIN_NONE) return false;
    snprintf(out->ssid, sizeof(out->ssid), "%s", HOST_NETWORK_NAME);
    out->password[0] = 0;
    return true;
}

bool network_catalogue_url(char* out, size_t size) {
    const char* url = getenv("PICOPICO_CATALOGUE");
    snprintf(out, size, "%s", url ? url : HOST_DEFAULT_CATALOGUE);
    return true;
}

NetworkState network_status(void) {
    return host_network_state;
}

NetworkState network_connect_begin(uint32_t timeout_ms) {
    if (host_network_state == NETWORK_CONNECTED || host_network_state == NETWORK_CONNECTING) return host_network_state;
    network_disconnect();
    if (host_join() == JOIN_NONE) return NETWORK_NO_CREDENTIALS;
    host_join_started = now();
    host_network_state = NETWORK_CONNECTING;
    return NETWORK_CONNECTING;
}

// how long each outcome takes to show, roughly as long as the console takes to find it out
NetworkState network_connect_poll(void) {
    if (host_network_state != NETWORK_CONNECTING) return host_network_state;
    uint32_t waited = now() - host_join_started;
    HostJoin join = host_join();
    uint32_t takes = join == JOIN_OK ? 1500 : join == JOIN_SLOW ? 10000 : 4000;
    if (waited < takes) return NETWORK_CONNECTING;
    NetworkState result = join == JOIN_OK || join == JOIN_SLOW ? NETWORK_CONNECTED
                        : join == JOIN_NOT_FOUND           ? NETWORK_NOT_FOUND
                        : join == JOIN_WRONG_PASSWORD      ? NETWORK_WRONG_PASSWORD
                                                           : NETWORK_NO_ADDRESS;
    host_network_state = result == NETWORK_CONNECTED ? NETWORK_CONNECTED : NETWORK_OFF;
    return result;
}

void network_disconnect(void) {
    host_network_state = NETWORK_OFF;
}

NetworkSetup network_setup_begin(void) {
    network_disconnect();
    host_network_state = NETWORK_SETUP;
    host_setup_started = now();
    return (NetworkSetup){.way = SETUP_FROM_PHONE, .network = "picopico-setup", .page = "192.168.4.1"};
}

bool network_setup_saved(void) {
    bool saved = host_network_state == NETWORK_SETUP && now() - host_setup_started >= HOST_SETUP_SAVES_MS;
    host_setup_saved |= saved;
    return saved;
}

typedef struct {
    uint32_t rate;
    uint32_t started;
    void (*progress)(uint32_t got, uint32_t total);
} HostPace;

// held back to the rate, as if the bytes came over the console's radio
static void host_pace(void* context, uint32_t got, uint32_t total) {
    const HostPace* pace = context;
    if (pace->rate > 0) {
        uint32_t due = pace->started + (uint32_t)((uint64_t)got * 1000 / pace->rate);
        if (now() < due) delay(due - now());
    }
    if (pace->progress) pace->progress(got, total);
}

FetchResult network_fetch(const char* url, uint32_t limit, HttpBody* out, void (*progress)(uint32_t got, uint32_t total)) {
    if (host_network_state != NETWORK_CONNECTED) {
        *out = (HttpBody){0};
        return FETCH_FAILED;
    }
    const char* kbps = getenv("PICOPICO_NET_KBPS");
    HostPace pace = {(kbps ? (uint32_t)atoi(kbps) : HOST_DEFAULT_KBPS) * 1024, now(), progress};
    return http_get(url, limit, out, host_pace, &pace);
}
