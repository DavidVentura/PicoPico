pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- pico-8 0.2.7's sprite numbers, sizes and the sheet's edges in spr, sspr, map, sget and fget/fset, checked against the real one
for y = 0, 127 do for x = 0, 127 do sset(x, y, (x + y) % 15 + 1) end end
for a = 0x2000, 0x2fff do poke(a, 1) end
local function lit()
  local n = 0
  for y = 0, 127 do for x = 0, 127 do if pget(x, y) ~= 0 then n += 1 end end end
  return n
end
local function drawn(f) camera() cls(0) f() camera() return lit() end
-- the 8x8 at x, y on screen is sprite n
local function shows(n, x, y)
  for j = 0, 7 do for i = 0, 7 do
    if pget(x + i, y + j) ~= sget(n % 16 * 8 + i, n \ 16 * 8 + j) then return false end
  end end
  return true
end
-- a sprite number is floored, and outside the sheet's 256 draws nothing however it's drawn
for n in all({256, 257, 300, 511, 1024, 32767, -1, -0.5, -0.01, -16, -256, -32768}) do
  assert(drawn(function() spr(n, 8, 8) end) == 0, "spr "..n)
  assert(drawn(function() spr(n, 8, 8, 1, 1, true, true) end) == 0, "flipped spr "..n)
  assert(drawn(function() spr(n, 8, 8, 2, 2) end) == 0, "2x2 spr "..n)
  assert(drawn(function() spr(n, 8, 8, 1.5, 1.5) end) == 0, "1.5x1.5 spr "..n)
  for v in all({0x60, 0x80}) do
    poke(0x5f54, v) assert(drawn(function() spr(n, 8, 8) spr(n, 8, 8, 2, 2) end) == 0, "spr "..n.." from "..v) poke(0x5f54, 0)
  end
end
assert(drawn(function() spr(1.5, 8, 8) end) == 64 and shows(1, 8, 8), "spr 1.5")
assert(drawn(function() spr(255.9, 8, 8) end) == 64 and shows(255, 8, 8), "spr 255.9")
-- sprites past the sheet's right and bottom edges aren't drawn
assert(drawn(function() spr(255, 8, 8, 2, 2) end) == 64 and shows(255, 8, 8), "2x2 from 255")
assert(drawn(function() spr(15, 8, 8, 2, 2) end) == 128 and shows(15, 8, 8) and shows(31, 8, 16), "2x2 from 15")
assert(drawn(function() spr(240, 8, 8, 1, 17) end) == 64 and shows(240, 8, 8), "1x17 from 240")
-- a fractional size leaves out the part of a pixel
assert(drawn(function() spr(0, 8, 8, 3.99, 1) end) == 31 * 8, "3.99 sprites wide")
assert(drawn(function() spr(0, 8, 8, 0.1, 0.1) end) == 0, "0.1 sprites")
assert(drawn(function() spr(0, 8, 8, 0.01, 1) end) == 0, "0.01 sprites wide")
cls(0) spr(0, 8, 8, 3.99, 1, true, false)
for i = 0, 30 do assert(pget(8 + i, 9) == sget(30 - i, 1), "flipped within 31 pixels") end
assert(drawn(function() spr(0, 8, 8, -1, 1) spr(0, 8, 8, 1, -1) end) == 0, "negative sizes")
-- far off screen is off screen; the camera's offset wraps around 16 bits
assert(drawn(function() spr(1, -32768, 0) spr(1, 0, -32768) spr(1, -32768, 0, 2, 2) spr(1, -32768, 0, 1, 1, true) end) == 0,
  "spr at -32768")
assert(drawn(function() camera(-32768, 0) spr(1, 32767, 0) end) == 56, "spr wrapped past the camera")
cls(0) camera(-32768, 0) spr(1, 32767, 0) camera()
for i = 0, 6 do assert(pget(i, 3) == sget(9 + i, 3), "the wrapped sprite's columns") end
assert(drawn(function() camera(32767, 0) spr(1, -32768, 0) end) == 64, "spr wrapped the other way")
assert(drawn(function() camera(-32768, 0) spr(1, 32767, 0, 2, 2) end) == 240, "2x2 spr wrapped")
assert(drawn(function() camera(0, -32768) spr(1, 0, 32767) end) == 56, "spr wrapped down")
-- sspr draws nothing from a source bigger than the sheet, even partly on it
assert(drawn(function() sspr(0, 0, 128, 128, 0, 0, 40, 40) end) == 1600, "sspr of the whole sheet")
assert(drawn(function() sspr(-10, -10, 128, 128, 0, 0, 40, 40) end) == 1369, "sspr partly off the sheet")
for s in all({129, 200, 256, 1000}) do
  assert(drawn(function() sspr(0, 0, s, s, 0, 0, 40, 40) sspr(0, 0, s, 8, 0, 0, 40, 8) sspr(0, 0, 8, s, 0, 0, 8, 40) end) == 0,
    "sspr "..s.." wide")
end
assert(drawn(function() sspr(0, 0, 8, 8, -32768, 0, 40, 40) sspr(0, 0, 8, 8, 0, -32768, 40, 40) sspr(-32768, 0, 8, 8, 0, 0, 40, 40)
  sspr(32767, 0, 8, 8, 0, 0, 40, 40) sspr(0, 0, 8, 8, 0, 0, -32768, 8) end) == 0, "sspr at the ends of 16 bits")
assert(drawn(function() camera(-32768, 0) sspr(8, 0, 8, 8, 32767, 0) end) == 56, "sspr wrapped past the camera")
assert(drawn(function() camera(-32768, 0) sspr(8, 0, 8, 8, 32767, 0, 16, 16) end) == 240, "stretched sspr wrapped")
-- a flip mirrors the part of the source on the sheet
cls(0) sspr(120, 0, 16, 16, 0, 0, 16, 16, true, true)
for j = 0, 15 do for i = 0, 15 do
  assert(pget(i, j) == (i < 8 and sget(127 - i, 15 - j) or 0), "flipped past the right edge")
end end
cls(0) sspr(-4, 0, 16, 16, 0, 0, 16, 16, true, false)
for i = 0, 15 do assert(pget(i, 5) == (i < 4 and 0 or sget(15 - i, 5)), "flipped past the left edge") end
cls(0) sspr(120, 63, 16, 16, 2, 3, 23, 18, true, false)
local from = {127, 126, 126, 125, 124, 124, 123, 122, 122, 121, 120, 120}
for k = 1, #from do assert(pget(1 + k, 3) == sget(from[k], 63), "stretched and flipped past the right edge") end
assert(pget(14, 3) == 0 and pget(1, 3) == 0, "nothing past the stretched part on the sheet")
-- map() wraps past the camera too
assert(drawn(function() camera(-32768, 0) map(0, 0, 32767, 0, 2, 2) end) == 240, "map wrapped past the camera")
assert(drawn(function() map(0, 0, -32768, 0, 2, 2) end) == 0, "map at -32768")
-- sget outside the sheet is 0
for c in all({{-1, 0}, {0, -1}, {128, 0}, {0, 128}, {200, 5}, {-200, 5}}) do assert(sget(c[1], c[2]) == 0, "sget "..c[1]..","..c[2]) end
assert(sget(1.5, 2.5) == sget(1, 2), "sget floors")
-- flags: outside the 256 sprites and bits 0-7 there are none, and nothing is set
for i = 0, 255 do poke(0x3000 + i, i) end
for n in all({256, 257, 511, -1, -2, -256, -0.5, 32767, -32768}) do assert(fget(n) == 0, "fget "..n) end
assert(fget(1.5) == 1 and fget(255) == 255, "fget in the sheet")
for b in all({8, 9, 16, 31, 32, -1, -8}) do assert(not fget(255, b), "fget bit "..b) end
assert(fget(255, 7) and fget(255, 1.5) and not fget(1, 1.5), "fget bits")
for n in all({256, -1, 300, -256}) do
  memset(0x3000, 0, 256) fset(n, 0x5a) fset(n, 3, true)
  for i = 0, 255 do assert(peek(0x3000 + i) == 0, "fset "..n) end
end
for b in all({8, 9, 16, -1}) do
  poke(0x3003, 0) fset(3, b, true) assert(peek(0x3003) == 0, "fset bit "..b)
  poke(0x3003, 255) fset(3, b, false) assert(peek(0x3003) == 255, "fset bit "..b.." clear")
end
poke(0x3003, 0) fset(3, 1.5, true) assert(peek(0x3003) == 2, "fset bit 1.5")
printh("sheet bounds ok")
