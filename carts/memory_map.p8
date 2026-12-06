pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- pico-8 0.2.7's remapping of the sprite sheet, screen and map (0x5f54-0x5f57), checked against the real one
memset(0x0, 0x11, 0x2000)
memset(0x6000, 0x77, 0x2000)
memset(0x8000, 0x33, 0x2000)
memset(0xa000, 0x66, 0x2000)
-- sprites come from the screen or an upper block; any other value is the sheet
for v in all({0x00, 0x20, 0x61, 0x81, 0xff}) do
  poke(0x5f54, v) cls(0) spr(0, 64, 64)
  assert(pget(64, 64) == 1, "sheet for "..v)
  assert(peek(0x5f54) == v, "register keeps "..v)
end
poke(0x5f54, 0x80) cls(0) spr(0, 64, 64) assert(pget(64, 64) == 3, "upper block")
-- peek and poke at 0x0000 reach the block too
assert(peek(0x0) == 0x33, "peek through the sheet's place")
poke(0x10, 0x45) assert(peek(0x8010) == 0x45, "poke through the sheet's place")
assert(sget(0, 0) == 3, "sget through it")
sset(1, 0, 9) assert(peek(0x8000) == 0x93, "sset through it")
poke(0x5f54, 0x60) cls(5) assert(peek(0x0) == 0x55, "the screen as the sheet")
poke(0x5f54, 0x00)
assert(peek(0x0) == 0x11, "the sheet again")
-- drawing goes to an upper block or into the sheet; any other value is the screen
poke(0x5f55, 0x81) pset(1, 0, 9) poke(0x5f55, 0x60)
assert(peek(0x6000) == 0x95, "screen for 0x81")
poke(0x5f55, 0xa0) pset(0, 0, 4)
assert(peek(0x6000) == 0x64 and peek(0xa000) == 0x64, "0x6000 reaches the upper block drawn to")
poke(0x5f55, 0x60)
memset(0x0, 0x11, 0x2000)
poke(0x5f55, 0x00) pset(1, 0, 9)
assert(peek(0x0) == 0x91 and peek(0x6000) == 0x91, "drawing into the sheet")
assert(sget(1, 0) == 9, "sget sees it")
cls(2) spr(0, 8, 0) assert(pget(8, 0) == 2, "sprites from the sheet being drawn")
poke(0x5f55, 0x60)
assert(peek(0x0) == 0x22 and sget(1, 0) == 2, "the sheet keeps what was drawn")
cls(0) spr(0, 0, 0) assert(pget(1, 0) == 2, "and draws it")
-- the map: its place and width, and as many rows as fit
for a = 0x1000, 0x2fff do poke(a, (a >> 8) & 0xff) end
for a = 0x8000, 0xffff do poke(a, (a >> 8) & 0xff | 1) end
local function rows() local y = 0 while y < 300 and mget(0, y) ~= 0 do y += 1 end return y end
local function cols() local x = 0 while x < 300 and mget(x, 0) ~= 0 do x += 1 end return x end
local expect = {
  {0x10, 128, 32}, {0x14, 128, 24}, {0x1f, 128, 2}, {0x20, 128, 64}, {0x24, 128, 56}, {0x2f, 128, 34},
  {0x80, 128, 256}, {0x81, 128, 254}, {0xf0, 128, 32}, {0x10, 64, 64}, {0x20, 64, 128}, {0x2f, 64, 68},
  {0x10, 0, 16}, {0x20, 0, 32}, {0x80, 0, 128}, {0x20, 32, 256}, {0x30, 128, 32}, {0x08, 128, 64}, {0x40, 128, 64},
}
for e in all(expect) do
  poke(0x5f56, e[1]) poke(0x5f57, e[2])
  assert(rows() == e[3], "rows at "..e[1].." "..e[2])
  assert(cols() == (e[2] == 0 and 256 or e[2]), "columns at "..e[1].." "..e[2])
end
poke(0x5f56, 0x24) poke(0x5f57, 128)
assert(mget(0, 23) == 0x2f and mget(0, 24) == 0x10, "rows go on from 0x1000")
poke(0x5f56, 0x80) poke(0x5f57, 200)
assert(mget(0, 100) == 0xcf, "a row in upper memory")
mset(3, 2, 0x55) assert(peek(0x8000 + 2 * 200 + 3) == 0x55, "mset there")
memset(0x8000, 0, 0x100) poke(0x8000, 1) poke(0x5f57, 128) memset(0x0, 0, 0x2000) memset(0x4, 0x77, 4) memset(0x44, 0x77, 4)
-- sprite 1's top rows are color 7
cls(0) map(0, 0, 0, 0, 2, 1) assert(pget(0, 0) == 7 and pget(8, 0) == 0, "map() from upper memory")
cls(0) tline(0, 0, 15, 0, 0, 0) assert(pget(0, 0) == 7 and pget(8, 0) == 0, "tline() from upper memory")
poke(0x5f54, 0x60) cls(0) pset(8, 0, 12) tline(0, 1, 15, 1, 0, 0) assert(pget(0, 1) == 12, "tline() with the screen as the sheet")
poke(0x5f54, 0) poke(0x5f56, 0x20)
printh("memory map ok")
