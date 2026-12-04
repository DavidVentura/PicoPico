pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- the level of tests/carts/mc_title.p8, which it goes back to; reload() reads the title's data
t=0
function _update()
 t+=1
 if t==10 then reload(0,0,16,"mc_title.p8") end
 if t==20 then load("mc_title.p8") end
end
function _draw()
 cls(2)
 print("level "..t,10,10,7)
end
