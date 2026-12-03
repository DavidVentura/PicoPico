// The network on a PC. The PC is already online, so joining is simulated to show every way it can go: PICOPICO_WIFI
// picks the outcome (ok, slow, not-found, wrong-password, no-address, or none for a console never set up; ok when
// unset). Fetching is real, over plain HTTP like the console's, from PICOPICO_CATALOGUE (the catalogue server on
// this machine when unset), slowed to PICOPICO_NET_KBPS (0 for full speed) so downloads take about as long as on
// the console. Setup is simulated too: it saves, as a phone would, a few seconds after it starts, and from then on
// joining works, as if the setup fixed whatever PICOPICO_WIFI said was wrong.
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "cart_storage.h"
#include "network.h"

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

void network_setup_begin(void) {
    network_disconnect();
    host_network_state = NETWORK_SETUP;
    host_setup_started = now();
}

bool network_setup_saved(void) {
    bool saved = host_network_state == NETWORK_SETUP && now() - host_setup_started >= HOST_SETUP_SAVES_MS;
    host_setup_saved |= saved;
    return saved;
}

const char* network_setup_name(void) {
    return "picopico-setup";
}

// http://host[:port]/path, the only kind of URL a catalogue has
static bool host_url_parse(const char* url, char* host, size_t host_size, char* port, size_t port_size, const char** path) {
    const char* prefix = "http://";
    if (strncmp(url, prefix, strlen(prefix)) != 0) return false;
    const char* at = url + strlen(prefix);
    const char* slash = strchr(at, '/');
    *path = slash ? slash : "/";
    size_t authority = slash ? (size_t)(slash - at) : strlen(at);
    const char* colon = memchr(at, ':', authority);
    size_t host_len = colon ? (size_t)(colon - at) : authority;
    if (host_len == 0 || host_len >= host_size) return false;
    memcpy(host, at, host_len);
    host[host_len] = 0;
    snprintf(port, port_size, "%.*s", colon ? (int)(authority - host_len - 1) : 2, colon ? colon + 1 : "80");
    return true;
}

static int host_connect(const char* host, const char* port) {
    struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM}, *found;
    if (getaddrinfo(host, port, &hints, &found) != 0) return -1;
    int sock = -1;
    for (struct addrinfo* a = found; a != NULL && sock < 0; a = a->ai_next) {
        sock = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (sock < 0) continue;
        // like the console's: a catalogue on the local network answers at once or not at all
        struct timeval timeout = {.tv_sec = 5};
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
        if (connect(sock, a->ai_addr, a->ai_addrlen) != 0) {
            close(sock);
            sock = -1;
        }
    }
    freeaddrinfo(found);
    return sock;
}

// reads the status line and headers, a byte at a time so nothing of the body is taken with them
static bool host_read_head(int sock, int* status, long* length) {
    char line[512];
    size_t len = 0;
    *status = 0;
    *length = -1;
    for (;;) {
        char c;
        if (recv(sock, &c, 1, 0) != 1) return false;
        if (c != '\n') {
            if (len + 1 < sizeof(line)) line[len++] = c;
            continue;
        }
        if (len > 0 && line[len - 1] == '\r') len--;
        line[len] = 0;
        if (len == 0) return *status != 0;
        if (*status == 0 && sscanf(line, "HTTP/%*s %d", status) != 1) return false;
        if (strncasecmp(line, "content-length:", 15) == 0) *length = atol(line + 15);
        len = 0;
    }
}

FetchResult network_fetch(const char* url, uint32_t limit, HttpBody* out, void (*progress)(uint32_t got, uint32_t total)) {
    *out = (HttpBody){0};
    char host[256], port[8];
    const char* path;
    if (host_network_state != NETWORK_CONNECTED || !host_url_parse(url, host, sizeof(host), port, sizeof(port), &path)) {
        return FETCH_FAILED;
    }
    int sock = host_connect(host, port);
    if (sock < 0) return FETCH_FAILED;
    char request[1024];
    int request_len = snprintf(request, sizeof(request), "GET %s HTTP/1.0\r\nHost: %s\r\n\r\n", path, host);
    int status;
    long length;
    FetchResult result = FETCH_OK;
    if (send(sock, request, request_len, 0) != request_len || !host_read_head(sock, &status, &length)) result = FETCH_FAILED;
    else if (status == 404) result = FETCH_NOT_FOUND;
    else if (status != 200 || length <= 0) result = FETCH_FAILED;
    else if (length > limit) result = FETCH_TOO_LARGE;
    uint8_t* data = result == FETCH_OK ? bulk_alloc(length + 1) : NULL;
    const char* kbps = getenv("PICOPICO_NET_KBPS");
    uint32_t rate = (kbps ? (uint32_t)atoi(kbps) : HOST_DEFAULT_KBPS) * 1024;
    uint32_t got = 0, started = now();
    while (result == FETCH_OK && got < length) {
        ssize_t n = recv(sock, data + got, MIN(length - got, 4096), 0);
        if (n <= 0) {
            result = FETCH_FAILED;
            break;
        }
        got += n;
        // held back to the rate, as if the bytes came over the console's radio
        if (rate > 0) {
            uint32_t due = started + (uint32_t)((uint64_t)got * 1000 / rate);
            if (now() < due) delay(due - now());
        }
        if (progress) progress(got, length);
    }
    close(sock);
    if (result != FETCH_OK) {
        free(data);
        return result;
    }
    // text bodies can be read as strings
    data[got] = 0;
    *out = (HttpBody){data, got};
    return FETCH_OK;
}
