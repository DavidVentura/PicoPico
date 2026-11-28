v2 issues:
- RX/TX to usb-serial chip inverted
- AP7333 3v3 LDO symbol had GND on pin 2; SOT23 is 1=IN 2=OUT 3=GND (symbol fixed, PCB not updated from schematic yet)
  - bodged with an LL33 flipped onto the ground pour
- no power path: STC4054 output feeds the system directly, board browns out (3v3 ~1.4V) on USB without battery
- button pull-ups R5-R8 have no value and aren't fitted; lines float (A/B read "pressed", menu skipped)
  - firmware uses internal pull-ups for now; GPIO34/35 (SELECT/START) have no internal pulls, need real resistors
  - B on GPIO2 is a strapping pin, must not be pulled high at boot (pull-up blocks download mode)
- audio BCLK/LRC not routed, only DOUT; I2S can't work
  - I2S driver also drives MCLK on GPIO0 (strapping pin)
- display flex comes in two variants (copper front/back); footprint only matches one, the other shows the panel mirrored/dark
- ST7735S panel RAM is 132x162, visible area at column +2 / row +1 (CONFIG_OFFSETX/Y)
- AP7333 is 300mA, little headroom for wifi bursts + backlight

firmware leftovers:
- poke4 nibble shifts wrong (>>8/16/24 instead of >>4/8/12), shootingstar renders broken
- st7789.c compiled via CMake srcs but unused (backend includes ili9340.c)
- board-v2 diverged from master
- builds only with IDF v4.4.3 (docker espressif/idf:v4.4.3, -DBACKEND=ESP32)
- static_game_data.h needs host luac (make luac in lua submodule)

v2 notes:
- "wrong" footprint for display
  - used the "connector" footprint but soldered...
  - should've used the solderable pinout (wider) or a connector..
- audio:
  - using resistor instead of voltage divider
  - shoddy audio idea of soldering pcb on pcb
  - direct soldering MAX98357 SKETCH
  - volume control (potentiometer) too far from edge
  - volume control footprint loose, no metal on mechanical holes
- testpoints very small
- labels very small
- battery JST different
- usb-micro not usb-c
- "jumpers" for display fuckups:
    - too close (side-by-side)
	- too large footprint for easy bridging? (MB)
- BUY STENCIL
