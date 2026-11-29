pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- peek, peek2 and peek4 with a count return that many values, as carts read back saves
function _init()
  poke4(0x5e00, 1.5, -2, 3)
  local a, b, c, d = peek4(0x5e00, 3)
  assert(a == 1.5 and b == -2 and c == 3 and d == nil, "peek4 with a count")
  poke2(0x4300, 7, -9)
  local e, f = peek2(0x4300, 2)
  assert(e == 7 and f == -9, "peek2 with a count")
  poke(0x4310, 4, 5, 6)
  local g, h, i = peek(0x4310, 3)
  assert(g == 4 and h == 5 and i == 6, "peek with a count")
  assert(peek(0x4310) == 4, "peek without a count")
  local t = {peek(0x4310, 3)}
  assert(#t == 3, "every value when all are taken")
  assert(select("#", peek(0x4310, 0)) == 0, "a count of 0")
  printh("peek ok")
end
