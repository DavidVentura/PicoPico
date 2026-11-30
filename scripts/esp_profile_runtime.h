#ifndef ESP_PROFILE_RUNTIME_H
#define ESP_PROFILE_RUNTIME_H
#define PROFILE_NOINSTR __attribute__((no_instrument_function))
typedef struct {
    uint16_t parent, child, sibling;
    uint16_t reserved;
    void* function;
    uint64_t cycles;
    uint32_t calls;
} ProfileNode;
static ProfileNode profile_nodes[PROFILE_NODE_LIMIT];
static uint16_t profile_current, profile_used = 1;
static uint32_t profile_last, profile_frame;
static bool profile_enabled;
static uint32_t PROFILE_NOINSTR profile_clock(void) {
    uint32_t value;
    __asm__ volatile("rsr.ccount %0" : "=a"(value));
    return value;
}
void PROFILE_NOINSTR __cyg_profile_func_enter(void* function, void* caller) {
    if (!profile_enabled) return;
    uint32_t now = profile_clock();
    profile_nodes[profile_current].cycles += (uint32_t)(now - profile_last);
    uint16_t child = profile_nodes[profile_current].child;
    while (child && profile_nodes[child].function != function) child = profile_nodes[child].sibling;
    if (!child) {
        if (profile_used == PROFILE_NODE_LIMIT) rt_error("profile call tree exceeded its node limit");
        child = profile_used++;
        profile_nodes[child].parent = profile_current;
        profile_nodes[child].function = function;
        profile_nodes[child].sibling = profile_nodes[profile_current].child;
        profile_nodes[profile_current].child = child;
    }
    profile_current = child;
    profile_nodes[child].calls++;
    profile_last = profile_clock();
}
void PROFILE_NOINSTR __cyg_profile_func_exit(void* function, void* caller) {
    if (!profile_enabled) return;
    uint32_t now = profile_clock();
    if (!profile_current || profile_nodes[profile_current].function != function) rt_error("profile call stack mismatch");
    profile_nodes[profile_current].cycles += (uint32_t)(now - profile_last);
    profile_current = profile_nodes[profile_current].parent;
    profile_last = profile_clock();
}
static char* PROFILE_NOINSTR profile_hex(char* out, uint32_t value, unsigned digits) {
    for (unsigned i=digits; i; --i) *out++ = "0123456789abcdef"[(value >> ((i-1)*4)) & 15];
    return out;
}
static void PROFILE_NOINSTR profile_print(const char* text, uint16_t length) {
    rt_value value=rt_str_new((const uint8_t*)text,length);
    rt_bi_printh(NULL,0,&value,1);
    rt_decref(value);
}
static void PROFILE_NOINSTR profile_dispatch(uint8_t entry);
static void PROFILE_NOINSTR profile_dump(void) {
    char begin[96] = "stack begin " PROFILE_CAPTURE_TAG " ";
    char* position = begin + sizeof("stack begin " PROFILE_CAPTURE_TAG " ") - 1;
    position = profile_hex(position, (uint32_t)profile_dispatch, 8); *position++ = ' ';
    position = profile_hex(position, PROFILE_CPU_MHZ, 4); *position++ = ' ';
    position = profile_hex(position, PROFILE_CAPTURE_FRAMES, 8);
    profile_print(begin, position - begin);
    for (uint16_t i=1;i<profile_used;i++) {
        ProfileNode* node=&profile_nodes[i];
        char line[64]={'s','t','a','c','k',' '}; char* out=line+6;
        out=profile_hex(out,i,4); *out++=' ';
        out=profile_hex(out,node->parent,4); *out++=' ';
        out=profile_hex(out,(uint32_t)node->function,8); *out++=' ';
        out=profile_hex(out,(uint32_t)(node->cycles >> 32),8);
        out=profile_hex(out,(uint32_t)node->cycles,8); *out++=' ';
        out=profile_hex(out,node->calls,8);
        profile_print(line,out-line);
    }
    profile_print("stack end",9);
}

#endif
