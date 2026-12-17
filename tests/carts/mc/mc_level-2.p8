pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- the level of tests/carts/mc/mc_title.p8, which it goes back to; reload() reads the title's data
t=0
function _update()
 t+=1
 if t==10 then
  reload(0,0,16,"mc_title.p8")
  -- as pico-8 does: a file that isn't there reads nothing and gives 0, and load() of it goes on with false;
  -- a file that is no string is the running cart for reload() and no cart for load()
  assert(reload(0,0,16,"mc_missing.p8")==0)
  assert(reload(0,0,16,5)==16)
  assert(load("mc_missing.p8")==false)
  assert(load(5)==false)
  -- a cart can open its cartdata again, or another's, which saves the one it had open first
  cartdata("picopico_mc_level")
  dset(0,7)
  cartdata("picopico_mc_other")
  assert(dget(0)==0)
  assert(cartdata("picopico_mc_level"))
  assert(dget(0)==7)
 end
 if t==20 then load("mc_title.p8") end
end
function _draw()
 cls(2)
 print("level "..t,10,10,7)
end
