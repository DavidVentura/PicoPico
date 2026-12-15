pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- main loop
-- pico-8's main loop looks up the callbacks every frame: a _draw the first _update defines draws that frame, and an
-- _update60 defined later runs twice a frame in place of _update, a 60th of a second apart, until it's cleared
-- (tests/expect_main_loop.cmake)
n=0
function _update()
 n+=1
 printh("update "..n.." "..time())
 if n==1 then
  _draw=function() printh("draw "..n) end
 end
 if n==3 then
  _update60=function()
   n+=1
   printh("update60 "..n.." "..time())
   if(n==9) _update60=nil
  end
 end
end
