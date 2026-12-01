// The catalogue of carts the console can download: <url>/<abi>/index.json lists the carts built for this
// firmware's console API, each at <url>/<abi>/<id>.cart (scripts/serve_carts.py serves or exports one).
#include "cJSON.h"
#include "cart_store.h"

extern const uint32_t cart_vector[];

// a cart file is a few hundred KB at most; the index a few KB
#define CATALOGUE_INDEX_LIMIT (64 * 1024)
#define CATALOGUE_CART_LIMIT (1024 * 1024)
_Static_assert(STORE_ID_MAX == CART_ID_LEN, "catalogue ids are cart store ids");

typedef struct {
    StoreCart* carts;
    uint16_t count;
} Catalogue;

typedef enum { CATALOGUE_OK, CATALOGUE_NO_URL, CATALOGUE_UNREADABLE, CATALOGUE_FETCH } CatalogueResult;

// a fetched catalogue, or why there is none: fetch holds the download's result for CATALOGUE_FETCH
typedef struct {
    CatalogueResult result;
    FetchResult fetch;
} CatalogueStatus;

static bool catalogue_url(char* out, size_t size, const char* file) {
    char base[CATALOGUE_URL_MAX];
    if (!network_catalogue_url(base, sizeof(base))) return false;
    snprintf(out, size, "%s/%08lx/%s", base, (unsigned long)cart_vector[0], file);
    return true;
}

// parses the index whole: an entry missing a field, or with one of the wrong kind, makes the index unreadable
static bool catalogue_parse(const char* text, Catalogue* out) {
    cJSON* root = cJSON_Parse(text);
    const cJSON* carts = cJSON_GetObjectItemCaseSensitive(root, "carts");
    if (!cJSON_IsArray(carts)) {
        cJSON_Delete(root);
        return false;
    }
    uint16_t count = cJSON_GetArraySize(carts);
    StoreCart* parsed = calloc(MAX(count, 1), sizeof(StoreCart));
    assert(parsed != NULL);
    for (uint16_t i = 0; i < count; i++) {
        const cJSON* entry = cJSON_GetArrayItem(carts, i);
        const cJSON* id = cJSON_GetObjectItemCaseSensitive(entry, "id");
        const cJSON* name = cJSON_GetObjectItemCaseSensitive(entry, "name");
        const cJSON* size = cJSON_GetObjectItemCaseSensitive(entry, "size");
        const cJSON* crc = cJSON_GetObjectItemCaseSensitive(entry, "crc32");
        const cJSON* label = cJSON_GetObjectItemCaseSensitive(entry, "label");
        if (!cJSON_IsString(id) || !cJSON_IsString(name) || !cJSON_IsNumber(size) || !cJSON_IsNumber(crc) ||
            !cJSON_IsBool(label) ||
            strlen(id->valuestring) > CART_ID_LEN) {
            free(parsed);
            cJSON_Delete(root);
            return false;
        }
        snprintf(parsed[i].id, sizeof(parsed[i].id), "%s", id->valuestring);
        snprintf(parsed[i].name, sizeof(parsed[i].name), "%s", name->valuestring);
        parsed[i].size = (uint32_t)size->valuedouble;
        parsed[i].crc32 = (uint32_t)crc->valuedouble;
        parsed[i].has_label = cJSON_IsTrue(label);
    }
    cJSON_Delete(root);
    *out = (Catalogue){parsed, count};
    return true;
}

CatalogueStatus catalogue_fetch(Catalogue* out) {
    *out = (Catalogue){0};
    char url[CATALOGUE_URL_MAX + 64];
    if (!catalogue_url(url, sizeof(url), "index.json")) return (CatalogueStatus){CATALOGUE_NO_URL, FETCH_OK};
    HttpBody body;
    FetchResult fetched = network_fetch(url, CATALOGUE_INDEX_LIMIT, &body, NULL);
    if (fetched != FETCH_OK) return (CatalogueStatus){CATALOGUE_FETCH, fetched};
    bool parsed = catalogue_parse((const char*)body.data, out);
    free(body.data);
    return (CatalogueStatus){parsed ? CATALOGUE_OK : CATALOGUE_UNREADABLE, FETCH_OK};
}

void catalogue_free(Catalogue* catalogue) {
    free(catalogue->carts);
    *catalogue = (Catalogue){0};
}

typedef enum { DOWNLOAD_OK, DOWNLOAD_FETCH, DOWNLOAD_DAMAGED, DOWNLOAD_INSTALL } DownloadResult;

typedef struct {
    DownloadResult result;
    FetchResult fetch;
    CartInstallResult install;
} DownloadStatus;

// downloads a cart the catalogue lists, checks it is the file the index describes, and installs it
DownloadStatus catalogue_install(const StoreCart* cart, void (*progress)(uint32_t got, uint32_t total)) {
    char file[CART_ID_LEN + 8];
    snprintf(file, sizeof(file), "%s.cart", cart->id);
    char url[CATALOGUE_URL_MAX + 64];
    assert(catalogue_url(url, sizeof(url), file));
    HttpBody body;
    FetchResult fetched = network_fetch(url, CATALOGUE_CART_LIMIT, &body, progress);
    if (fetched != FETCH_OK) return (DownloadStatus){DOWNLOAD_FETCH, fetched, INSTALL_OK};
    if (body.size != cart->size || cart_store_crc32(body.data, body.size) != cart->crc32) {
        free(body.data);
        return (DownloadStatus){DOWNLOAD_DAMAGED, FETCH_OK, INSTALL_OK};
    }
    uint32_t offset;
    CartInstallResult installed = cart_store_install(cart->id, body.data, body.size, &offset);
    free(body.data);
    return (DownloadStatus){installed == INSTALL_OK ? DOWNLOAD_OK : DOWNLOAD_INSTALL, FETCH_OK, installed};
}

const char* catalogue_status_text(CatalogueStatus status) {
    switch (status.result) {
        case CATALOGUE_OK: return "ok";
        case CATALOGUE_NO_URL: return "no catalogue set";
        case CATALOGUE_UNREADABLE: return "the catalogue can't be read";
        case CATALOGUE_FETCH: return network_fetch_text(status.fetch);
    }
    abort();
}

const char* catalogue_download_text(DownloadStatus status) {
    switch (status.result) {
        case DOWNLOAD_OK: return "installed";
        case DOWNLOAD_FETCH: return network_fetch_text(status.fetch);
        case DOWNLOAD_DAMAGED: return "the download arrived damaged";
        case DOWNLOAD_INSTALL: return cart_install_result_text(status.install);
    }
    abort();
}
