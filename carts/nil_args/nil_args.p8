pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- a console function's argument passed as nil against one not passed, each checked against pico-8 0.2.7: a nil reads
-- 0 where one not passed takes its default, and how many the call passes picks what it does
function via(f,...) return f(...) end
function lit(v) return v end
function count(...) return select('#',...) end
-- whether any pixel of the 16x16 corner is lit
function drawn()
 for y=0,15 do for x=0,15 do if pget(x,y)!=0 then return true end end end
 return false
end
for y=0,7 do for x=8,15 do sset(x,y,7) end end
-- spr draws one sprite unless the call passes a width, then reading its height, which nil or not passed is 0
local none=lit(nil)
cls() spr(1,0,0) assert(drawn(),"spr")
cls() spr(1,0,0,nil) assert(not drawn(),"spr nil width")
cls() spr(1,0,0,1) assert(not drawn(),"spr width alone")
cls() spr(1,0,0,1,nil) assert(not drawn(),"spr nil height")
cls() spr(1,0,0,'x') assert(not drawn(),"spr text width")
cls() spr(1,0,0,none) assert(not drawn(),"spr nil width value")
cls() spr(1,0,0,1,none) assert(not drawn(),"spr nil height value")
cls() spr(1,0,0,1,1,none) assert(drawn(),"spr nil flip")
cls() spr(1,none,none) assert(drawn(),"spr nil position")
cls() via(spr,1,0,0) assert(drawn(),"spr through a function")
cls() via(spr,1,0,0,nil) assert(not drawn(),"spr nil width through a function")
cls() via(spr,1,0,0,1) assert(not drawn(),"spr width alone through a function")
-- sspr draws at the size it takes unless the call passes a width
cls() sspr(8,0,8,8,0,0) assert(drawn(),"sspr")
cls() sspr(8,0,8,8,0,0,nil) assert(not drawn(),"sspr nil width")
cls() sspr(8,0,8,8,0,0,8) assert(not drawn(),"sspr width alone")
cls() sspr(8,0,8,8,0,0,none,none) assert(not drawn(),"sspr nil size value")
cls() via(sspr,8,0,8,8,0,0,8,nil) assert(not drawn(),"sspr nil height through a function")
-- pset needs where it is, nil as it may be
cls() color(7) pset(3) assert(not drawn(),"pset without y")
cls() pset(3,nil) assert(pget(3,0)==7,"pset nil y")
cls() pset(3,none,8) assert(pget(3,0)==8,"pset nil y value")
cls() via(pset,3) assert(not drawn(),"pset without y through a function")
cls() pset(3,4,nil) assert(pget(3,4)==0 and peek(0x5f25)==0,"pset nil color") color(7)
-- circles need where they are
cls() circfill(4) assert(not drawn(),"circfill without y")
cls() circfill(4,4,nil) assert(pget(4,4)==7 and pget(5,4)==0,"circfill nil radius")
cls() circfill(4,4) assert(pget(4,6)==7,"circfill default radius")
cls() via(circ,4) assert(not drawn(),"circ without y through a function")
-- a nil color is 0, where none passed keeps the pen's
color() assert(peek(0x5f25)==6,"color()")
color(nil) assert(peek(0x5f25)==0,"color(nil)")
color(7) line(8) assert(peek(0x5f25)==8,"line(col)")
color(7) cls() rectfill(0,0,3,3) assert(pget(0,0)==7,"rectfill pen")
cls() rectfill(0,0,3,3,nil) assert(not drawn(),"rectfill nil color")
-- the clip needs the whole rectangle
clip(2,2,5,5) clip(0,0,10) assert(peek(0x5f22)==128,"clip without h")
clip(2,2,5,5) via(clip,0,0,10) assert(peek(0x5f22)==128,"clip without h through a function")
clip(2,2,5,5) clip(0,0,10,nil) assert(peek(0x5f23)==0,"clip nil h")
clip()
-- a nil palette alone resets, and with a color to map it to is color 0
pal() pal(nil,9,0) assert(peek(0x5f00)==0x19,"pal nil color")
pal(nil) assert(peek(0x5f00)==0x10,"pal(nil)")
-- the pokes write a value when the call passes none
poke(0x4300,5) poke(0x4300) assert(peek(0x4300)==0,"poke()")
poke(0x4300,5,6) poke2(0x4300) assert(peek(0x4300)==0 and peek(0x4301)==0,"poke2()")
poke(0x4300,5) via(poke,0x4300) assert(peek(0x4300)==0,"poke() through a function")
-- peek reads none for a nil count
assert(count(peek(0x4300,nil))==0 and count(peek(0x4300))==1,"peek nil count")
assert(count(via(peek,0x4300,nil))==0,"peek nil count through a function")
-- reload copies nothing for a nil length
poke(0x4300,5) reload(0x4300,0,nil) assert(peek(0x4300)==5,"reload nil length")
-- fset(n) sets nothing, fset(n,nil) clears every flag
fset(1,0xff) fset(1) assert(fget(1)==0xff,"fset(n)")
fset(1,nil) assert(fget(1)==0,"fset(n,nil)")
fset(0,3) assert(fget(nil)==3,"fget(nil)")
-- print shows nil's text
cursor(0,0) assert(print(nil,0,0)==20,"print(nil)")
-- stat() is stat(1)'s kind, a number, where stat(nil) is stat(0)
assert(type(stat())=="number","stat()")
printh("ok")
