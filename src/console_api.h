#ifndef CONSOLE_API_H
#define CONSOLE_API_H
#include "rt.h"

// The pico-8 console functions the engine provides to carts, each implemented as p8_<name> with the lbw
// builtin calling convention. The compiler reads this list to resolve calls, and the firmware exports
// every entry to the ELF loader, so it is the one place that defines the console API.
// X(name, results, kinds, effects): how many values a call gives (VARIES: it depends on the arguments, as peek's
// count does; BY_COUNT(n0, n1, ...): n0 for a call passing no arguments, n1 for one passing one, and the last for any
// call passing more), the kinds they can be, NONE or NUMBER, BOOLEAN, STRING, TABLE and NIL joined by |, and
// what else a call does, NONE or these joined by |: RETAINS, it keeps an argument past the call or gives a table,
// both of which the compiler must place on the heap; READS, it reads the contents of a table in its first argument;
// CALLS, it can run the cart's code; SUSPENDS, it can pause the cart until a later frame; ALLOCATES, what it gives
// can be objects it made. Every function here talks to the console, and none writes the contents of a table it is
// passed.
#define CONSOLE_API(X) \
    X(btn, 1, NUMBER|BOOLEAN, NONE) \
    X(btnp, 1, NUMBER|BOOLEAN, NONE) \
    X(camera, 2, NUMBER, NONE) \
    X(cartdata, 1, BOOLEAN, NONE) \
    X(circ, 0, NONE, NONE) \
    X(circfill, 0, NONE, NONE) \
    X(clip, 4, NUMBER, NONE) \
    X(cls, 0, NONE, NONE) \
    X(color, 1, NUMBER, NONE) \
    X(cstore, 0, NONE, NONE) \
    X(cursor, 3, NUMBER, NONE) \
    X(dget, 1, NUMBER, NONE) \
    X(dset, 0, NONE, NONE) \
    X(extcmd, 0, NONE, NONE) \
    X(fget, BY_COUNT(0, 1), NUMBER|BOOLEAN, NONE) \
    X(fillp, 1, NUMBER, NONE) \
    X(flip, 0, NONE, CALLS|SUSPENDS) \
    X(fset, 0, NONE, NONE) \
    X(line, 0, NONE, NONE) \
    X(load, 1, BOOLEAN, NONE) \
    X(ls, 1, TABLE, RETAINS|ALLOCATES) \
    X(map, 0, NONE, NONE) \
    X(memcpy, 0, NONE, NONE) \
    X(memset, 0, NONE, NONE) \
    X(menuitem, 0, NONE, RETAINS) \
    X(mget, 1, NUMBER, NONE) \
    X(mset, 0, NONE, NONE) \
    X(music, 0, NONE, NONE) \
    X(oval, 0, NONE, NONE) \
    X(ovalfill, 0, NONE, NONE) \
    X(pal, VARIES, NUMBER, READS) \
    X(palt, 1, NUMBER|BOOLEAN, NONE) \
    X(peek, VARIES, NUMBER, NONE) \
    X(peek2, VARIES, NUMBER, NONE) \
    X(peek4, VARIES, NUMBER, NONE) \
    X(pget, 1, NUMBER, NONE) \
    X(poke, 0, NONE, NONE) \
    X(poke2, 0, NONE, NONE) \
    X(poke4, 0, NONE, NONE) \
    X(print, BY_COUNT(0, 2), NUMBER, NONE) \
    X(pset, 0, NONE, NONE) \
    X(rect, 0, NONE, NONE) \
    X(rectfill, 0, NONE, NONE) \
    X(reload, 1, NUMBER, NONE) \
    X(reset, 0, NONE, NONE) \
    X(rrect, 0, NONE, NONE) \
    X(rrectfill, 0, NONE, NONE) \
    X(run, 0, NONE, NONE) \
    X(scoresub, 2, NIL|NUMBER, NONE) \
    X(_set_fps, 0, NONE, NONE) \
    X(_update_buttons, 0, NONE, NONE) \
    X(holdframe, 0, NONE, NONE) \
    X(stop, 0, NONE, NONE) \
    X(serial, VARIES, NUMBER, NONE) \
    X(sfx, VARIES, NUMBER, NONE) \
    X(sget, 1, NUMBER, NONE) \
    X(spr, 0, NONE, NONE) \
    X(sset, 0, NONE, NONE) \
    X(sspr, 0, NONE, NONE) \
    X(stat, 1, NUMBER|BOOLEAN|STRING|NIL, ALLOCATES) \
    X(tline, BY_COUNT(1, 1, 0), NUMBER, NONE) \
    X(t, 1, NUMBER, NONE) \
    X(time, 1, NUMBER, NONE)

// Entries the compiler calls instead of the generic one when it can tell which fits a call, taking the first
// that does: X(name, function, result, fewest, most, parameters...). A call fits when it passes between fewest
// and most arguments (MANY: no limit) and gives a number to every NUM parameter it passes; a call whose
// argument count is unknown only fits an entry for any count without NUM parameters. Results are NONE, NUMBER
// (fix32 bits), BOOLEAN, SCALAR (an rt_value holding no reference) or OPTIONAL, a SCALAR that is nil where the call
// gives nothing, for a function that gives one value or none. Parameters are NUM(default), fix32 bits
// in an int32_t with the default for a missing argument, VALUE, an rt_value that is nil when missing, or ARGS,
// the argument array as the call gives it. A last NUMS(default) takes every argument past the others as an array
// of fix32 words and their count, each the number the generic entry reads for it: a call fits when it passes a
// known number of arguments and each of these is a number or a constant, which the compiler reads as a number. A
// last COUNT is a uint16_t, how many arguments the call passes, for an entry that reads an argument the call
// doesn't pass otherwise than the nil or default it is given for it, as pico-8 reads spr's height as 0 when the call
// passes a width alone. The firmware exports every function named here.
#define CONSOLE_DIRECT_API(X) \
    X(time, p8_time_value, NUMBER, 0, MANY) \
    X(t, p8_time_value, NUMBER, 0, MANY) \
    X(print, p8_print_cursor, NUMBER, 1, 2, ARGS) \
    X(print, p8_print_at, NUMBER, 3, MANY, ARGS) \
    X(sfx, p8_sfx_raw, OPTIONAL, 1, MANY, NUM(0), NUM(-1), NUM(0), NUM(0)) \
    X(sfx, p8_sfx_args, OPTIONAL, 0, MANY, ARGS) \
    X(pset, p8_pset_values, NONE, 0, MANY, VALUE, VALUE, VALUE, COUNT) \
    X(spr, p8_spr_raw, NONE, 0, 5, NUM(0), NUM(0), NUM(0), NUM(0), NUM(0), COUNT) \
    X(spr, p8_spr_values, NONE, 0, 7, VALUE, VALUE, VALUE, VALUE, VALUE, VALUE, VALUE, COUNT) \
    X(spr, p8_spr_args, NONE, 0, MANY, ARGS) \
    X(sspr, p8_sspr_values, NONE, 0, 10, VALUE, VALUE, VALUE, VALUE, VALUE, VALUE, VALUE, VALUE, VALUE, VALUE, COUNT) \
    X(pal, p8_pal_reset, NONE, 0, 0) \
    X(pal, p8_pal_raw, NUMBER, 2, MANY, NUM(0), NUM(0), NUM(0)) \
    X(btn, p8_btn_mask, NUMBER, 0, 0) \
    X(btn, p8_btn_raw, BOOLEAN, 1, MANY, NUM(0), NUM(0)) \
    X(btn, p8_btn_value, BOOLEAN, 1, MANY, VALUE, VALUE) \
    X(btn, p8_btn_args, SCALAR, 0, MANY, ARGS) \
    X(btnp, p8_btnp_mask, NUMBER, 0, 0) \
    X(btnp, p8_btnp_raw, BOOLEAN, 1, MANY, NUM(0), NUM(0)) \
    X(btnp, p8_btnp_value, BOOLEAN, 1, MANY, VALUE, VALUE) \
    X(btnp, p8_btnp_args, SCALAR, 0, MANY, ARGS) \
    X(poke, p8_poke_raw, NONE, 2, 2, NUM(0), NUM(0)) \
    X(poke4, p8_poke4_words, NONE, 2, MANY, NUM(0), NUMS(0))

int32_t p8_time_value(void);
void p8_poke_raw(int32_t addr, int32_t value);
void p8_poke4_words(int32_t addr, const int32_t* words, uint16_t count);
int32_t p8_print_at(const rt_value* args, uint16_t nargs);
int32_t p8_print_cursor(const rt_value* args, uint16_t nargs);

rt_value p8_sfx_raw(int32_t n, int32_t channel, int32_t offset, int32_t length);
rt_value p8_sfx_args(const rt_value* args, uint16_t nargs);
void p8_spr_raw(int32_t n, int32_t x, int32_t y, int32_t w, int32_t h, uint16_t nargs);
void p8_spr_args(const rt_value* args, uint16_t nargs);
void p8_pset_values(rt_value x, rt_value y, rt_value color, uint16_t nargs);
void p8_spr_values(rt_value n, rt_value x, rt_value y, rt_value w, rt_value h, rt_value flip_x, rt_value flip_y,
                   uint16_t nargs);
void p8_sspr_values(rt_value sx, rt_value sy, rt_value sw, rt_value sh, rt_value dx, rt_value dy, rt_value dw,
                    rt_value dh, rt_value flip_x, rt_value flip_y, uint16_t nargs);
void p8_pal_reset(void);
int32_t p8_pal_raw(int32_t color, int32_t to, int32_t mode);
int32_t p8_btn_mask(void);
int32_t p8_btnp_mask(void);
bool p8_btn_raw(int32_t idx, int32_t player);
bool p8_btnp_raw(int32_t idx, int32_t player);
bool p8_btn_value(rt_value idx, rt_value player);
bool p8_btnp_value(rt_value idx, rt_value player);
rt_value p8_btn_args(const rt_value* args, uint16_t nargs);
rt_value p8_btnp_args(const rt_value* args, uint16_t nargs);

#define CONSOLE_DECLARE(name, results, kinds, effects) void p8_##name(rt_value* out, uint8_t nout, const rt_value* args, uint16_t nargs);
CONSOLE_API(CONSOLE_DECLARE)
#undef CONSOLE_DECLARE

#endif
