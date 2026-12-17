pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- a game of two carts: this title, then its level (tests/carts/mc/mc_level-2.p8), which comes back here
t=0
function _update()
 t+=1
 if t==20 then load("#mc_level","back to title",stat(6)) end
end
function _draw()
 cls(1)
 print("title "..t,10,10,7)
end
