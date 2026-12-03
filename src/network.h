#ifndef NETWORK_H
#define NETWORK_H
#include <stdbool.h>
#include <stdint.h>

// What the store needs from a console's network: joining the network it was set up for, without blocking, and
// fetching files from the catalogue. The ESP does it over Wi-Fi (esp/network.c); a PC simulates joining and
// fetches over its own connection (src/network_host.c).

#define CATALOGUE_URL_MAX 128

typedef struct {
    char ssid[33];
    char password[65];
} WifiCredentials;

// what joining the saved network came to; the failures are only returned, the radio is off again after one
typedef enum {
    NETWORK_OFF,
    NETWORK_CONNECTING,
    NETWORK_CONNECTED,
    NETWORK_NO_CREDENTIALS,
    NETWORK_NOT_FOUND,
    NETWORK_WRONG_PASSWORD,
    NETWORK_NO_ADDRESS,
    NETWORK_FAILED,
    NETWORK_SETUP
} NetworkState;

typedef enum { FETCH_OK, FETCH_FAILED, FETCH_NOT_FOUND, FETCH_TOO_LARGE, FETCH_NO_MEMORY } FetchResult;

// a downloaded body, from bulk_alloc; the caller frees data
typedef struct {
    uint8_t* data;
    uint32_t size;
} HttpBody;

bool network_credentials(WifiCredentials* out);
bool network_catalogue_url(char* out, size_t size);
NetworkState network_status(void);
// Starts joining the saved network; network_connect_poll says how it goes. Already connected, or already joining,
// stays as it is.
NetworkState network_connect_begin(uint32_t timeout_ms);
NetworkState network_connect_poll(void);
void network_disconnect(void);
// GETs url, refusing bodies over limit; progress, when given, hears of each chunk
FetchResult network_fetch(const char* url, uint32_t limit, HttpBody* out, void (*progress)(uint32_t got, uint32_t total));
// setup: the console becomes an access point a phone joins to pick the network and catalogue
void network_setup_begin(void);
bool network_setup_saved(void);
const char* network_setup_name(void);

#endif
