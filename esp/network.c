// Wi-Fi and HTTP for the console's own screens, which download carts from a catalogue. The radio is only up
// while they use it: its buffers don't fit beside a running cart's tables, nor its power bursts beside a game.
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "freertos/event_groups.h"

#define NETWORK_NAMESPACE "network"
#define CATALOGUE_URL_MAX 128
#define CONNECT_ATTEMPTS 3

typedef struct {
    char ssid[33];
    char password[65];
} WifiCredentials;

typedef enum { NETWORK_OFF, NETWORK_CONNECTED, NETWORK_NO_CREDENTIALS, NETWORK_FAILED, NETWORK_SETUP } NetworkState;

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
        // while setting up, the station side only scans
        if (network_state != NETWORK_SETUP) esp_wifi_connect();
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

static httpd_handle_t setup_server;
static bool clock_syncing;

static void clock_synced(struct timeval* now) {
    char text[32];
    time_t seconds = now->tv_sec;
    strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", localtime(&seconds));
    printf("clock: set to %s\n", text);
}

// There's no battery-backed clock, so the time comes from the network whenever the radio is up. The server the
// DHCP lease names goes first; most home routers name none, hence the pool after it.
static void clock_sync_prepare(void) {
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(1, ESP_SNTP_SERVER_LIST("pool.ntp.org"));
    config.start = false;
    config.server_from_dhcp = true;
    config.renew_servers_after_new_IP = true;
    config.index_of_first_server = 1;
    config.ip_event_to_renew = IP_EVENT_STA_GOT_IP;
    config.sync_cb = clock_synced;
    // the DHCP request only asks for a time server when this is set up before it goes out
    ESP_ERROR_CHECK(esp_netif_sntp_init(&config));
    clock_syncing = true;
}

void network_disconnect(void) {
    if (network_state == NETWORK_OFF) return;
    if (clock_syncing) {
        esp_netif_sntp_deinit();
        clock_syncing = false;
    }
    if (setup_server != NULL) {
        httpd_stop(setup_server);
        setup_server = NULL;
    }
    esp_wifi_stop();
    // giving its memory back is the point of stopping
    ESP_ERROR_CHECK(esp_wifi_deinit());
    network_address[0] = 0;
    network_state = NETWORK_OFF;
}

// the parts that outlive a connection, made once
static void network_prepare(void) {
    if (network_events != NULL) return;
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    network_events = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, network_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, network_event, NULL));
}

NetworkState network_connect(uint32_t timeout_ms) {
    if (network_state == NETWORK_CONNECTED) return NETWORK_CONNECTED;
    // setup has the radio as an access point
    network_disconnect();
    WifiCredentials credentials;
    if (!network_credentials(&credentials)) return NETWORK_NO_CREDENTIALS;
    network_prepare();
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
    clock_sync_prepare();
    ESP_ERROR_CHECK(esp_wifi_start());
    EventBits_t bits = xEventGroupWaitBits(network_events, CONNECTED_BIT | FAILED_BIT, pdFALSE, pdFALSE,
                                           pdMS_TO_TICKS(timeout_ms));
    if (!(bits & CONNECTED_BIT)) {
        network_disconnect();
        return NETWORK_FAILED;
    }
    network_state = NETWORK_CONNECTED;
    ESP_ERROR_CHECK(esp_netif_sntp_start());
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

// Setup: the console becomes an open access point serving a page where a phone picks the network to join and
// the catalogue to download from. It scans once before anyone joins, since scanning hops channels under them.
#define SETUP_NETWORK "picopico-setup"
#define SETUP_SCAN_MAX 16
#define SETUP_FORM_MAX 512

static wifi_ap_record_t setup_scan[SETUP_SCAN_MAX];
static uint16_t setup_scan_count;
static volatile bool setup_saved;

static void html_send_escaped(httpd_req_t* req, const char* text) {
    char out[4 * 33 * 2];
    size_t n = 0;
    for (const char* c = text; *c && n < sizeof(out) - 7; c++) {
        const char* entity = *c == '<' ? "&lt;" : *c == '>' ? "&gt;" : *c == '&' ? "&amp;" : *c == '"' ? "&quot;" : NULL;
        if (entity == NULL) {
            out[n++] = *c;
            continue;
        }
        n += snprintf(out + n, sizeof(out) - n, "%s", entity);
    }
    httpd_resp_send_chunk(req, out, n);
}

static esp_err_t setup_page(httpd_req_t* req) {
    char catalogue[CATALOGUE_URL_MAX] = "";
    network_catalogue_url(catalogue, sizeof(catalogue));
    httpd_resp_set_type(req, "text/html");
    httpd_resp_sendstr_chunk(req, "<!doctype html><meta name=viewport content='width=device-width'><title>picopico</title>"
                                  "<body style='font-family:sans-serif;max-width:24em;margin:2em auto'><h2>picopico setup</h2>"
                                  "<form method=post action=/save><p>Network<br><select name=ssid>");
    for (uint16_t i = 0; i < setup_scan_count; i++) {
        const char* name = (const char*)setup_scan[i].ssid;
        // a network seen on several access points is listed once
        bool seen = name[0] == 0;
        for (uint16_t j = 0; j < i && !seen; j++) seen = strcmp(name, (const char*)setup_scan[j].ssid) == 0;
        if (seen) continue;
        httpd_resp_sendstr_chunk(req, "<option>");
        html_send_escaped(req, name);
        httpd_resp_sendstr_chunk(req, "</option>");
    }
    httpd_resp_sendstr_chunk(req, "</select><p>Password<br><input name=password type=password>"
                                  "<p>Catalogue<br><input name=catalogue size=32 value=\"");
    html_send_escaped(req, catalogue);
    httpd_resp_sendstr_chunk(req, "\"><p><button>Save</button></form>");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// a field of an application/x-www-form-urlencoded body, decoded; false when it's missing, malformed or too long
static bool form_field(const char* body, const char* key, char* out, size_t size) {
    size_t key_len = strlen(key);
    for (const char* at = body; at != NULL && *at; at = strchr(at, '&') ? strchr(at, '&') + 1 : NULL) {
        if (strncmp(at, key, key_len) != 0 || at[key_len] != '=') continue;
        size_t n = 0;
        for (const char* c = at + key_len + 1; *c && *c != '&'; c++) {
            if (n + 1 >= size) return false;
            if (*c == '+') {
                out[n++] = ' ';
                continue;
            }
            if (*c != '%') {
                out[n++] = *c;
                continue;
            }
            int high = hex_digit(c[1]), low = high < 0 ? -1 : hex_digit(c[2]);
            if (low < 0) return false;
            out[n++] = (char)(high << 4 | low);
            c += 2;
        }
        out[n] = 0;
        return true;
    }
    return false;
}

static esp_err_t setup_save(httpd_req_t* req) {
    char body[SETUP_FORM_MAX + 1];
    if (req->content_len > SETUP_FORM_MAX) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "too long");
        return ESP_OK;
    }
    int got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, body + got, req->content_len - got);
        if (n <= 0) return ESP_FAIL;
        got += n;
    }
    body[got] = 0;
    WifiCredentials credentials = {0};
    char catalogue[CATALOGUE_URL_MAX];
    if (!form_field(body, "ssid", credentials.ssid, sizeof(credentials.ssid)) || credentials.ssid[0] == 0 ||
        !form_field(body, "password", credentials.password, sizeof(credentials.password)) ||
        !form_field(body, "catalogue", catalogue, sizeof(catalogue))) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "pick a network");
        return ESP_OK;
    }
    network_credentials_save(&credentials);
    // a catalogue left empty keeps the one before
    if (catalogue[0]) network_catalogue_url_save(catalogue);
    httpd_resp_sendstr(req, "<!doctype html><meta name=viewport content='width=device-width'>"
                            "<body style='font-family:sans-serif'><h2>Saved</h2>The console will connect to it now.");
    setup_saved = true;
    return ESP_OK;
}

// starts setup; network_disconnect ends it
void network_setup_begin(void) {
    network_disconnect();
    network_prepare();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    wifi_config_t ap = {.ap = {.ssid = SETUP_NETWORK, .ssid_len = strlen(SETUP_NETWORK), .channel = 1,
                               .authmode = WIFI_AUTH_OPEN, .max_connection = 2}};
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    network_state = NETWORK_SETUP;
    ESP_ERROR_CHECK(esp_wifi_start());
    setup_scan_count = SETUP_SCAN_MAX;
    if (esp_wifi_scan_start(NULL, true) != ESP_OK || esp_wifi_scan_get_ap_records(&setup_scan_count, setup_scan) != ESP_OK) {
        setup_scan_count = 0;
    }
    setup_saved = false;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    ESP_ERROR_CHECK(httpd_start(&setup_server, &config));
    const httpd_uri_t page = {.uri = "/", .method = HTTP_GET, .handler = setup_page};
    const httpd_uri_t save = {.uri = "/save", .method = HTTP_POST, .handler = setup_save};
    ESP_ERROR_CHECK(httpd_register_uri_handler(setup_server, &page));
    ESP_ERROR_CHECK(httpd_register_uri_handler(setup_server, &save));
}

bool network_setup_saved(void) {
    return setup_saved;
}

const char* network_setup_name(void) {
    return SETUP_NETWORK;
}
