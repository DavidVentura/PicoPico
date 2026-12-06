pico-8 cartridge // http://www.pico-8.com
version 42
__lua__
-- oval, ovalfill, rect, rectfill, circ, circfill and line as pico-8 0.2.7 draws them: every box of sizes from 0 to
-- 300 wide and tall, then random shapes under the draw palette, clip, camera, fill patterns with and without
-- transparency, the secondary palette and inverted fills. Each case's screen is hashed and every 128 cases' hashes
-- are compared with what pico-8 gives.
s=0x1234.5678
function r(n) s^^=s<<13 s^^=s>>>17 s^^=s<<5 return flr(s)%n end
function screen_hash() local h=0 for a=0x6000,0x7ffc,4 do h=((h^^peek4(a))<<>5)+0x3c6e.f372 end return h end
function reset() pal() palt() fillp() clip() camera() poke(0x5f34,0) color(6) end
expected=split"0x9c3d.43e4,0xdc8a.5e98,0x5526.0773,0xf3de.e97b,0x6472.22ec,0xa293.9d31,0x1067.153f,0x33c1.0e32,0xb330.3be8,0x1440.dfde,0xf081.f55d,0x171d.4065,0x7983.2d3d,0x51be.414b,0x5b76.941f,0x14e6.6106,0xd526.81fd,0xdab6.ab32,0xff97.41d3,0x2fa6.ba19,0x2948.1467,0x0ba4.fadc,0x216e.c267,0xaab2.8c82,0xb0ec.0991,0x455b.a5c0,0xf869.5abf,0xb196.2ddb,0xeb54.0f29,0x8dd0.2a85,0x931d.2565,0x6c51.6313,0x4dab.7754,0xac6b.0e95,0x00f9.09b1,0x0b65.e27d,0x6b48.41a1,0xbdf2.b481,0xb8ac.0568,0xed5b.dfce,0x27f9.b372,0xd226.863b,0xd184.201e,0x9b14.caaa,0xc847.ffd8,0x8c6c.0e17,0x1df3.a9a0,0x9a15.a15b,0xb06f.8b58,0xaea8.3a22,0xca67.6d33,0xa83d.ce86"
n,block,blocks=0,0,{}
function case_done()
 n+=1
 block=((block^^screen_hash())<<>3)+0x9e37.79b9
 if n%128==0 then
  add(blocks,block)
  if PRINT then printh(tostr(block,true)) else assert(block==expected[#blocks],"shapes from case "..(n-127).." on") end
  block=0
 end
end
sizes=split"0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,19,20,21,24,25,31,32,33,40,47,50,63,64,65,100,127,128,129,150,200,255,256,257,300"
for filled=0,1 do
 for w in all(sizes) do
  for h in all(sizes) do
   reset() cls(1)
   local x0,y0=64-w\2+n%3-1,64-h\2+n%5-2
   local x1,y1=x0+w,y0+h
   -- every other case gives the corners the other way round
   if n%2==1 then x0,y0,x1,y1=x1,y1,x0,y0 end
   if filled==0 then oval(x0,y0,x1,y1,8) else ovalfill(x0,y0,x1,y1,8) end
   case_done()
  end
 end
end
function coord(big) if big then return r(700)-300 end return r(180)-26 end
function draw_state()
 reset() cls(r(16))
 if r(3)==0 then for k=0,15 do pal(k,r(16)) end end
 if r(3)==0 then clip(r(140)-6,r(140)-6,r(140),r(140)) end
 if r(3)==0 then camera(r(100)-50,r(100)-50) end
 if r(2)==0 then
  local pattern=r(256)*256+r(256)-0x8000
  if r(2)==0 then pattern+=0.5 end
  if r(4)==0 then pattern+=0.125 end
  fillp(pattern)
 end
 local c=r(256)
 if r(8)==0 then poke(0x5f34,r(4)) c+=r(16)*0x0.1000+0x1000.0000 end
 if r(4)==0 then for k=0,15 do poke(0x5f60+k,r(256)) end end
 return c
end
for i=1,2072 do
 local c=draw_state()
 for k=1,1+r(4) do
  local big=r(5)==0
  local x0,y0,x1,y1=coord(big),coord(big),coord(big),coord(big)
  if r(3)==0 then x1=x0+r(12) y1=y0+r(12) end
  if r(2)==0 then oval(x0,y0,x1,y1,c) else ovalfill(x0,y0,x1,y1,c) end
 end
 case_done()
end
for i=1,1056 do
 local c=draw_state()
 for k=1,1+r(4) do
  local big=r(5)==0
  local x0,y0,x1,y1=coord(big),coord(big),coord(big),coord(big)
  if r(3)==0 then x1=x0+r(12) y1=y0+r(12) end
  local kind,radius=r(5),big and r(200)-20 or r(40)-3
  if kind==0 then rect(x0,y0,x1,y1,c)
  elseif kind==1 then rectfill(x0,y0,x1,y1,c)
  elseif kind==2 then circ(x0,y0,radius,c)
  elseif kind==3 then circfill(x0,y0,radius,c)
  else line(x0,y0,x1,y1,c) end
 end
 case_done()
end
assert(PRINT or #blocks==#expected,"cases")
