pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- tline samples the map; each case checks the pixels it drew
function _init()
  -- sprite 1: even rows count up 1..8 across, odd rows are all 9
  for y = 0, 7 do
    for x = 0, 7 do
      sset(8 + x, y, y % 2 == 0 and x + 1 or 9)
    end
  end
  mset(0, 0, 1)
  mset(1, 0, 1)
  cls(5)
  -- along x, one map pixel per screen pixel, over two cells
  tline(0, 0, 15, 0, 0, 0)
  for x = 0, 15 do assert(pget(x, 0) == x % 8 + 1, "row at " .. x) end
  -- down a column of the map
  tline(0, 10, 0, 17, 0, 0, 0, 1 / 8)
  for i = 0, 7 do assert(pget(0, 10 + i) == (i % 2 == 0 and 1 or 9), "column at " .. i) end
  -- half speed: each map pixel twice
  tline(0, 20, 7, 20, 0, 0, 1 / 16)
  for x = 0, 7 do assert(pget(x, 20) == flr(x / 2) + 1, "stretched at " .. x) end
  -- an empty cell draws nothing
  tline(0, 30, 7, 30, 2, 0)
  for x = 0, 7 do assert(pget(x, 30) == 5, "empty cell at " .. x) end
  -- the camera moves the line, not the map
  camera(10, 0)
  tline(10, 40, 17, 40, 0, 0)
  camera()
  for x = 0, 7 do assert(pget(x, 40) == x + 1, "camera at " .. x) end
  -- layers: only cells whose sprite has those flags
  tline(0, 50, 7, 50, 0, 0, 1 / 8, 0, 2)
  assert(pget(0, 50) == 5, "layer not set")
  fset(1, 1, true)
  tline(0, 50, 7, 50, 0, 0, 1 / 8, 0, 2)
  assert(pget(0, 50) == 1, "layer set")
  printh("tline ok")
end
