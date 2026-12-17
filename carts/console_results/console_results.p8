pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- what console functions give and do where pico-8 0.2.7 gives something other than the obvious, each checked
-- against it
function via(f,...) return f(...) end
function count(...) return select('#',...) end
-- called bare, print and fget give nothing
assert(count(print())==0 and count(via(print))==0,"print()")
assert(count(fget())==0 and count(via(fget))==0,"fget()")
-- tline(bits) sets the precision of tline's map coordinates and gives the one it replaces, 0 the default of 13
assert(tline()==13 and via(tline)==13,"tline()")
assert(tline(16)==13 and tline()==16,"tline(16)")
for y=0,7 do for x=0,31 do sset(x,y,(x+y)%15+1) end end
mset(0,0,0) mset(1,0,1) mset(2,0,2) mset(3,0,3)
function row() local s="" for x=0,15 do s=s..pget(x,0).."," end return s end
cls() tline(0,0,15,0,8,1) assert(row()=="10,10,10,10,10,10,10,10,11,11,11,11,11,11,11,11,","tline at 16 bits")
reset() assert(tline()==16,"reset keeps tline's precision")
assert(tline(0)==16 and tline()==13,"tline(0)")
cls() tline(0,0,15,0,1,0.125) assert(row()=="10,11,12,13,14,15,1,2,3,4,5,6,7,8,9,10,","tline at 13 bits")
-- reload gives the length, and reloads everything unless the call passes a length
poke(0x10,7) poke(0x4300,7)
assert(reload()==0x4300 and peek(0x10)==0,"reload()")
poke(0x10,7) assert(reload(0x4300,8)==0x4300 and peek(0x10)==0 and peek(0x4300)==7,"reload without a length")
assert(reload(0x4300,0,16)==16 and peek(0x4300)==0,"reload(d,s,l)")
-- serial gives nothing for text in place of an address
assert(count(serial(0xfe,'x'))==0 and count(serial(0xfe,'x',2))==1,"serial text address")
-- with no music, stat's pattern, patterns played and ticks are -1
music(-1) assert(stat(54)==-1 and stat(55)==-1 and stat(56)==-1,"stat without music")
-- rounded corners are a circle a pixel wider than the radius, which is at most a pixel short of half the size
function inset(y) local x=0 while pget(x,y)==0 do x+=1 end return x end
cls() rrectfill(0,0,40,40,8,7) assert(inset(0)==7 and inset(1)==5 and inset(2)==3 and inset(4)==2 and inset(7)==0,"rrectfill r8")
cls() rrectfill(0,0,10,10,8,7) assert(inset(0)==3 and inset(3)==0,"rrectfill radius cap")
cls() rrect(0,0,40,40,3,7) assert(pget(3,0)==7 and pget(2,0)==0 and pget(1,1)==7 and pget(2,1)==7 and pget(0,3)==7,"rrect r3")
-- sfx gives the channel it plays on, -1 for stopping, and nothing for releasing, for -2 as the channel or for a
-- channel past 3; with every channel busy it takes the last, and with every one the music's, none
for n=0,63 do local a=0x3200+n*68 for i=0,31 do poke2(a+i*2,0x0a18) end poke(a+65,255) end
assert(sfx(5)==0 and sfx(6)==1 and sfx(7)==2 and sfx(8)==3 and sfx(9)==3 and sfx(5)==0,"sfx channels")
assert(sfx(-1)==-1 and sfx(-1,1)==-1 and via(sfx,-1)==-1,"sfx stopping")
assert(sfx(2,1)==1 and sfx(3,1,4,8)==1 and via(sfx,2,2)==2,"sfx on a channel")
assert(count(sfx(-2))==0 and count(sfx(-2,1))==0 and count(sfx(2,-2))==0 and count(sfx(2,4))==0,"sfx giving nothing")
assert(count(sfx())==0 and count(via(sfx,-2))==0 and count(via(sfx,2,4))==0,"sfx giving nothing through a function")
local played=sfx(70,0) assert(played==0 and stat(46)==63,"sfx past the last")
sfx(-1) for p=0,3 do poke(0x3100+p*4,1,2,3,4) end
music(0,0,15) assert(sfx(9)==-1,"sfx with every channel the music's") music(-1)
printh("ok")
