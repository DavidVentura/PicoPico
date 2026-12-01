// Wi-Fi and HTTP for the console's own screens, which download carts from a catalogue. The radio is only up
// while they use it: its buffers don't fit beside a running cart's tables, nor its power bursts beside a game.
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_netif.h"
#include "freertos/event_groups.h"

#define NETWORK_NAMESPACE "network"
#define CONNECT_ATTEMPTS 3

typedef struct {
    char ssid[33];
    char password[65];
} WifiCredentials;

typedef enum { NETWORK_OFF, NETWORK_CONNECTED, NETWORK_NO_CREDENTIALS, NETWORK_FAILED } NetworkState;

typedef enum { FETCH_OK, FETCH_FAILED, FETCH_NOT_FOUND, FETCH_TOO_LARGE, FETCH_NO_MEMORY } FetchResult;

// a downloaded body, in PSRAM; the caller frees data
typedef struct {
    uint8_t* data;
    uint32_t size;
} HttpBody;

static NetworkState network_state = NETWORK_OFF;
static EventGroupHandle_t network_events;
static uint8_t connect_attempts;
static char network_address[16];
#define CONNECTED_BIT BIT0
#define FAILED_BIT BIT1

static bool network_read(const char* key, char* out, size_t size) {
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NETWORK_NAMESPACE, NVS_READONLY, &nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) return false;
    ESP_ERROR_CHECK(err);
    err = nvs_get_str(nvs, key, out, &size);
    nvs_close(nvs);
    if (err == ESP_ERR_NVS_NOT_FOUND) return false;
    ESP_ERROR_CHECK(err);
    return true;
}

static void network_write(const char* key, const char* value) {
    nvs_handle_t nvs;
    ESP_ERROR_CHECK(nvs_open(NETWORK_NAMESPACE, NVS_READWRITE, &nvs));
    ESP_ERROR_CHECK(nvs_set_str(nvs, key, value));
    ESP_ERROR_CHECK(nvs_commit(nvs));
    nvs_close(nvs);
}

bool network_credentials(WifiCredentials* out) {
    return network_read("ssid", out->ssid, sizeof(out->ssid)) &&
           network_read("password", out->password, sizeof(out->password));
}

void network_credentials_save(const WifiCredentials* credentials) {
    network_write("ssid", credentials->ssid);
    network_write("password", credentials->password);
}

// where the catalogue lives, without the trailing slash: the console reads <url>/<abi>/index.json
bool network_catalogue_url(char* out, size_t size) {
    return network_read("catalogue", out, size);
}

void network_catalogue_url_save(const char* url) {
    network_write("catalogue", url);
}

const char* network_ip(void) {
    return network_address;
}

static void network_event(void* arg, esp_event_base_t base, int32_t id, void* data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
        return;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        // the first attempt often fails while the access point is still waking up to the console
        if (++connect_attempts < CONNECT_ATTEMPTS) {
            esp_wifi_connect();
            return;
        }
        xEventGroupSetBits(network_events, FAILED_BIT);
        return;
    }
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t* got = data;
        snprintf(network_address, sizeof(network_address), IPSTR, IP2STR(&got->ip_info.ip));
        xEventGroupSetBits(network_events, CONNECTED_BIT);
    }
}

void network_disconnect(void) {
    if (network_state == NETWORK_OFF) return;
    esp_wifi_stop();
    // giving its memory back is the point of stopping
    ESP_ERROR_CHECK(esp_wifi_deinit());
    network_address[0] = 0;
    network_state = NETWORK_OFF;
}

NetworkState network_connect(uint32_t timeout_ms) {
    if (network_state == NETWORK_CONNECTED) return NETWORK_CONNECTED;
    WifiCredentials credentials;
    if (!network_credentials(&credentials)) return NETWORK_NO_CREDENTIALS;
    if (network_events == NULL) {
        // the parts that outlive a connection, made once
        ESP_ERROR_CHECK(esp_netif_init());
        ESP_ERROR_CHECK(esp_event_loop_create_default());
        esp_netif_create_default_wifi_sta();
        network_events = xEventGroupCreate();
        ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, network_event, NULL));
        ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, network_event, NULL));
    }
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    // the credentials are the console's own, kept with its settings
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    wifi_config_t config = {0};
    memcpy(config.sta.ssid, credentials.ssid, strlen(credentials.ssid));
    memcpy(config.sta.password, credentials.password, strlen(credentials.password));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
    connect_attempts = 0;
    xEventGroupClearBits(network_events, CONNECTED_BIT | FAILED_BIT);
    network_state = NETWORK_FAILED;
    ESP_ERROR_CHECK(esp_wifi_start());
    EventBits_t bits = xEventGroupWaitBits(network_events, CONNECTED_BIT | FAILED_BIT, pdFALSE, pdFALSE,
                                           pdMS_TO_TICKS(timeout_ms));
    if (!(bits & CONNECTED_BIT)) {
        network_disconnect();
        return NETWORK_FAILED;
    }
    network_state = NETWORK_CONNECTED;
    return NETWORK_CONNECTED;
}

// GETs url into PSRAM, refusing bodies over limit; progress, when given, hears of each chunk
FetchResult network_fetch(const char* url, uint32_t limit, HttpBody* out, void (*progress)(uint32_t got, uint32_t total)) {
    *out = (HttpBody){0};
    esp_http_client_config_t config = {.url = url, .timeout_ms = 10000};
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (esp_http_client_open(client, 0) != ESP_OK) {
        esp_http_client_cleanup(client);
        return FETCH_FAILED;
    }
    int64_t length = esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);
    FetchResult result = FETCH_OK;
    if (status == 404) result = FETCH_NOT_FOUND;
    else if (status != 200 || length <= 0) result = FETCH_FAILED;
    else if (length > limit) result = FETCH_TOO_LARGE;
    uint8_t* data = NULL;
    if (result == FETCH_OK) {
        data = heap_caps_malloc(length + 1, MALLOC_CAP_SPIRAM);
        if (data == NULL) result = FETCH_NO_MEMORY;
    }
    uint32_t got = 0;
    while (result == FETCH_OK && got < length) {
        int n = esp_http_client_read(client, (char*)data + got, MIN(length - got, 4096));
        if (n <= 0) {
            result = FETCH_FAILED;
            break;
        }
        got += n;
        if (progress) progress(got, length);
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (result != FETCH_OK) {
        free(data);
        return result;
    }
    // text bodies can be read as strings
    data[got] = 0;
    *out = (HttpBody){data, got};
    return FETCH_OK;
}

const char* network_fetch_text(FetchResult result) {
    switch (result) {
        case FETCH_OK: return "ok";
        case FETCH_FAILED: return "the download failed";
        case FETCH_NOT_FOUND: return "not in the catalogue";
        case FETCH_TOO_LARGE: return "too large";
        case FETCH_NO_MEMORY: return "no memory for it";
    }
    abort();
}
