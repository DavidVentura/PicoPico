// Cart data: the 256 bytes at 0x5e00 (64 numbers through dget/dset) that a cart keeps between runs once it names
// them with cartdata(). Flash wears and stalls the game while it's written, so changes are saved at most once a
// second, and when the cart stops.

#define CARTDATA_ADDR 0x5e00
#define CARTDATA_SAVE_INTERVAL_MS 1000

// no cartdata() call yet when empty
static CartdataId cartdata_id;
static bool cartdata_dirty;
static uint32_t cartdata_saved_at;

static uint8_t* cartdata_bytes(void) {
    return &ram[CARTDATA_ADDR - 0x4300];
}

// 1 to 64 of a-z, 0-9, _ and -: pico-8's manual leaves out -, but published carts use it
bool cartdata_id_parse(const uint8_t* text, uint16_t len, CartdataId* out) {
    if (len == 0 || len > CARTDATA_ID_MAX) return false;
    for (uint16_t i = 0; i < len; i++) {
        uint8_t c = text[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    memset(out, 0, sizeof(*out));
    memcpy(out->text, text, len);
    return true;
}

bool cartdata_is_open(void) {
    return cartdata_id.text[0] != '\0';
}

// whether the cart had saved data; without it, the region starts zeroed
bool cartdata_open(CartdataId id) {
    assert(!cartdata_is_open());
    cartdata_id = id;
    cartdata_saved_at = now();
    bool found = storage_load_cartdata(&cartdata_id, cartdata_bytes());
    if (!found) memset(cartdata_bytes(), 0, CARTDATA_SIZE);
    return found;
}

// any write to the region; only an opened cartdata is kept
void cartdata_touch(void) {
    if (cartdata_is_open()) cartdata_dirty = true;
}

void cartdata_flush(void) {
    if (!cartdata_dirty) return;
    storage_save_cartdata(&cartdata_id, cartdata_bytes());
    cartdata_dirty = false;
    cartdata_saved_at = now();
}

// called once per frame
void cartdata_frame(void) {
    if (cartdata_dirty && now() - cartdata_saved_at >= CARTDATA_SAVE_INTERVAL_MS) cartdata_flush();
}

// for the next cart; what this one changed must have been flushed
void cartdata_close(void) {
    assert(!cartdata_dirty);
    memset(&cartdata_id, 0, sizeof(cartdata_id));
}

// dget/dset's numbers are 16.16 fixed point, little-endian, as in pico-8's memory
int32_t cartdata_get(uint8_t index) {
    const uint8_t* p = cartdata_bytes() + index * 4;
    return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
}

void cartdata_set(uint8_t index, int32_t bits) {
    uint8_t* p = cartdata_bytes() + index * 4;
    for (uint8_t i = 0; i < 4; i++) p[i] = (uint32_t)bits >> (8 * i);
    cartdata_touch();
}
