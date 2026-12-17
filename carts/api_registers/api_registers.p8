pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- the hardware registers and feature bits of pico-8 0.2.7, each checked against the real one
local function lit(x0, y0, x1, y1)
  local n = 0
  for y = y0, y1 do
    for x = x0, x1 do
      if (pget(x, y) != 0) n += 1
    end
  end
  return n
end

-- 0x5f36 0x4: print leaves the cursor where the text ended
cls()
cursor(0, 0)
print("ab")
assert(peek(0x5f26) == 0 and peek(0x5f27) == 6, "a newline")
poke(0x5f36, 0x4)
cursor(0, 0)
print("ab")
assert(peek(0x5f26) == 8 and peek(0x5f27) == 0, "no newline")
print("cd", 10, 20)
assert(peek(0x5f26) == 18 and peek(0x5f27) == 20, "no newline at a place")
poke(0x5f36, 0)
-- "\0" ends the text there too
cursor(0, 0)
print("ab\0")
assert(peek(0x5f26) == 8 and peek(0x5f27) == 0, "terminated")
-- printing at the cursor scrolls the screen once it reaches the bottom, unless 0x5f36 0x40
cls()
cursor(0, 120)
print("x", 7)
assert(peek(0x5f27) == 120, "scrolled")
assert(lit(0, 114, 3, 118) > 0 and lit(0, 120, 127, 127) == 0, "scrolled up")
cls()
poke(0x5f36, 0x40)
cursor(0, 120)
print("x", 7)
assert(peek(0x5f27) == 126, "not scrolled")
assert(lit(0, 120, 3, 124) > 0, "drawn where printed")
poke(0x5f36, 0)
-- 0x5f36 0x80: text wraps at the screen's edge, back to where it started
cls()
print("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 0, 0, 7)
assert(lit(0, 6, 127, 11) == 0, "no wrap")
cls()
poke(0x5f36, 0x80)
print("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 4, 0, 7)
assert(lit(4, 6, 20, 11) > 0 and lit(0, 6, 3, 11) == 0, "wrapped")
poke(0x5f36, 0)
-- "\^r" wraps at a boundary of its own, in 4s
cls()
print("\^r4aaaaa", 0, 0, 7)
assert(lit(0, 6, 15, 11) > 0 and lit(16, 0, 127, 11) == 0, "wrapped at 16")

-- 0x5f36 0x2: circles of radius n.5 or more are n with the middle row and column doubled
cls()
poke(0x5f36, 0x2)
circfill(64, 64, 2.5, 7)
assert(pget(67, 64) == 7 and pget(61, 64) == 0 and pget(62, 64) == 7, "wide circfill")
assert(pget(64, 67) == 7 and pget(64, 61) == 0, "tall circfill")
cls()
circ(64, 64, 2.5, 7)
assert(pget(67, 64) == 7 and pget(66, 64) == 0 and pget(62, 64) == 7, "wide circ")
cls()
circfill(64, 64, 2.4, 7)
assert(pget(67, 64) == 0 and pget(66, 64) == 7, "below a half")
poke(0x5f36, 0)
cls()
circfill(64, 64, 2.5, 7)
assert(pget(67, 64) == 0 and pget(66, 64) == 7, "without the bit")

-- 0x5f36 0x8: map draws sprite 0
cls()
sset(0, 0, 9)
mset(0, 0, 0)
map(0, 0, 0, 0, 1, 1)
assert(pget(0, 0) == 0, "sprite 0 left out")
poke(0x5f36, 0x8)
map(0, 0, 0, 0, 1, 1)
assert(pget(0, 0) == 9, "sprite 0 drawn")
cls()
tline(0, 0, 7, 0, 0, 0, 1 / 8, 0)
assert(pget(0, 0) == 9, "tline draws sprite 0")
poke(0x5f36, 0)
sset(0, 0, 0)

-- 0x5f36 0x10: reading off the sprite sheet, the map or the screen gives 0x5f59, 0x5f5a and 0x5f5b
poke(0x5f59, 3)
poke(0x5f5a, 4)
poke(0x5f5b, 5)
assert(sget(-1, 0) == 0 and mget(-1, 0) == 0 and pget(-1, 0) == 0, "zeros")
poke(0x5f36, 0x10)
assert(sget(-1, 0) == 3 and mget(-1, 0) == 4 and pget(-1, 0) == 5, "values")
clip(0, 0, 10, 10)
assert(pget(20, 20) == 0, "outside the clip is still 0")
clip()
poke(0x5f36, 0)

-- 0x5f35: line() forgets where the last line ended, so the next line from it only starts there
cls()
line()
assert(peek(0x5f35) == 1, "line end unset")
line(5, 5, 7)
assert(peek(0x5f35) == 0 and lit(0, 0, 127, 127) == 0, "only a start")
line(20, 5, 7)
assert(pget(5, 5) == 7 and pget(20, 5) == 7, "drawn from the start")
poke(0x5f35, 1)
line(30, 30)
assert(pget(30, 30) == 0, "poked")

-- 0x5f44: the random generator's state, which srand(0) sets as pico-8 boots it
srand(0)
assert(peek4(0x5f44) == 0xd67c.e1e8 and peek4(0x5f48) == 0x42cf.adf8, "srand(0) state")
srand(5)
local hi, lo = peek4(0x5f44), peek4(0x5f48)
local first = rnd()
poke4(0x5f44, hi, lo)
assert(rnd() == first, "state restored")

-- 0x5f4c: each player's held buttons; btn() sees what a cart pokes, and has the second player's in its high byte
poke(0x5f4d, 1)
assert(btn(0, 1) and btn() & 0x100 != 0 and not btnp(0, 1), "second player")
poke(0x5f4e, 4)
assert(btn(2, 2), "third player")
poke(0x5f4c, 2)
assert(btn(1) and peek(0x5f4c) == 2, "first player")
-- _update_buttons() reads the buttons again, as each frame does, over what was poked, and gives nothing
poke(0x5f4d, 1)
assert(select("#", _update_buttons()) == 0, "_update_buttons gives nothing")
assert(btn() == 0 and peek(0x5f4c) == 0 and peek(0x5f4d) == 0 and peek(0x5f4e) == 0, "buttons read again")
-- a press is the hardware's alone: buttons poked on are pressed neither in the frame nor at the next update
poke(0x5f4c, 0x12)
poke(0x5f4d, 1)
assert(btnp() == 0 and not btnp(4) and not btnp(0, 1), "a poke isn't a press")
_update_buttons()
assert(btn() == 0 and btnp() == 0 and not btnp(0, 1), "nor is it after an update")

-- scoresub() is offline, as pico-8 is without the BBS: nil and 0, whatever it's given
local function offline(...)
  local a, b = ...
  return select("#", ...) == 2 and a == nil and b == 0
end
assert(offline(scoresub()) and offline(scoresub("level", 100)) and offline(scoresub(5, -1, {}, true)), "scoresub")

-- trace() gives the message and the stack traceback under it, which compiled code has no frames for
assert(sub(trace("hi"), 1, 19) == "hi\nstack traceback:", "trace")
assert(sub(trace(), 1, 16) == "stack traceback:", "trace without a message")
assert(sub(trace(12), 1, 19) == "12\nstack traceback:", "trace a number")
local t = {}
assert(trace(t) == t, "trace a table")
printh("registers ok")
