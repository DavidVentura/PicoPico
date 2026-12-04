#include <stdatomic.h>
// Which cart starts next, and what a cart that load()ed it hands over: the parameter stat(6) reads, and a
// breadcrumb, the pause menu entry that goes back to the cart that called load().

// pico-8's limit on load()'s parameter
#define HANDOFF_PARAM_MAX 1024
// what the pause menu shows of a breadcrumb
#define BREADCRUMB_MAX 16

typedef struct {
    const GameCart* cart;
    StartingMemory memory;
    char param[HANDOFF_PARAM_MAX + 1];
    // NULL when there is nothing to go back to
    const GameCart* breadcrumb_cart;
    char breadcrumb[BREADCRUMB_MAX + 1];
} Handoff;

static Handoff handoff;

// a cart picked from the console's menu: no parameter and no way back
void handoff_select(const GameCart* cart) {
    handoff = (Handoff){.cart = cart, .memory = MEMORY_CLEARED};
}

static void copy_text(char* dst, size_t size, const uint8_t* text, uint16_t len) {
    size_t n = len < size - 1 ? len : size - 1;
    // the breadcrumb hands no text, as NULL
    if (n > 0) memcpy(dst, text, n);
    dst[n] = '\0';
}

// ends the running cart and starts `cart`; an empty breadcrumb leaves no way back
_Noreturn void handoff_load(const GameCart* cart, const uint8_t* param, uint16_t param_len, const uint8_t* breadcrumb,
                            uint16_t breadcrumb_len) {
    const GameCart* caller = loaded_cart;
    handoff_select(cart);
    handoff.memory = MEMORY_KEPT;
    copy_text(handoff.param, sizeof(handoff.param), param, param_len);
    if (breadcrumb_len > 0) {
        handoff.breadcrumb_cart = caller;
        copy_text(handoff.breadcrumb, sizeof(handoff.breadcrumb), breadcrumb, breadcrumb_len);
    }
    cart_end(CART_LOAD);
}

typedef struct {
    const uint8_t* text;
    uint16_t len;
} CartName;

// a name as carts write it, down to what identifies the cart: "#sabre_duel", "sabre_duel.p8" and
// "sabre_duel.p8.png" all name sabre_duel, and BBS versions ("loop-4") name their cart without the version
static CartName cart_name_stem(const uint8_t* text, uint16_t len) {
    if (len > 0 && text[0] == '#') {
        text++;
        len--;
    }
    if (len >= 7 && memcmp(text + len - 7, ".p8.png", 7) == 0) len -= 7;
    else if (len >= 3 && memcmp(text + len - 3, ".p8", 3) == 0) len -= 3;
    uint16_t digits = len;
    while (digits > 0 && text[digits - 1] >= '0' && text[digits - 1] <= '9') digits--;
    if (digits > 0 && digits < len && text[digits - 1] == '-') len = digits - 1;
    return (CartName){text, len};
}

// the installed cart a name refers to, of any game, or NULL
const GameCart* cart_by_name(const uint8_t* text, uint16_t len) {
    CartName wanted = cart_name_stem(text, len);
    for (uint16_t i = 0; i < cart_count(); i++) {
        const GameCart* cart = cart_at(i);
        CartName have = cart_name_stem((const uint8_t*)cart->filename, strlen(cart->filename));
        if (have.len == wanted.len && memcmp(have.text, wanted.text, wanted.len) == 0) return cart;
    }
    return NULL;
}

// a game a host asked to start (the ESP's debug console): asked from another task, so the main loop picks it up and
// starts the game's entry itself, from the launcher or at the running cart's next flip()
static char requested_game[CART_ID_MAX + 1];
static atomic_bool request_pending;

typedef enum { REQUEST_TAKEN, REQUEST_BUSY, REQUEST_TOO_LONG } RequestResult;

RequestResult handoff_request(const char* game) {
    if (strlen(game) > CART_ID_MAX) return REQUEST_TOO_LONG;
    if (atomic_load(&request_pending)) return REQUEST_BUSY;
    strcpy(requested_game, game);
    atomic_store(&request_pending, true);
    return REQUEST_TAKEN;
}

// the entry of the game a host asked for, once; a game that isn't installed, or one built for another console, is
// reported instead
const GameCart* handoff_take_request(void) {
    if (!atomic_load(&request_pending)) return NULL;
    const GameCart* entry = NULL;
    for (uint16_t i = 0; i < cart_count() && entry == NULL; i++) {
        const GameCart* cart = cart_at(i);
        if (strcmp(cart->id, requested_game) == 0 && strcmp(cart->game, requested_game) == 0) entry = cart;
    }
    if (entry == NULL) printf("run: no game %s installed\n", requested_game);
    else if (!entry->runnable) printf("run: %s was built for another console\n", requested_game);
    else printf("run: starting %s\n", entry->filename);
    atomic_store(&request_pending, false);
    return entry != NULL && entry->runnable ? entry : NULL;
}
