pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- restarts itself until its saved count reaches 3: cart data has to survive run()
cartdata("picopico_cartdata-test")
n = dget(0) + 1
dset(0, n)
assert(peek4(0x5e00) == n, "dset and peek4 disagree")
frames = 0

function _update()
  frames += 1
  if n < 3 then
    -- time() keeps going across run() in the test harness; lost data would leave n at 1
    assert(t() < n, "cart data didn't survive run()")
    if (frames == 5) run()
  end
end

function _draw()
  cls()
  print("started " .. n .. " times", 10, 60, 7)
end
