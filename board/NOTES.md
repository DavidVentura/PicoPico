v2 issues:
- RX/TX to usb-serial chip inverted
- AP7333 3v3 LDO symbol had GND on pin 2; SOT23 is 1=IN 2=OUT 3=GND (symbol fixed, PCB not updated from schematic yet)
  - bodged with an LL33 flipped onto the ground pour
- no power path: STC4054 output feeds the system directly, board browns out (3v3 ~1.4V) on USB without battery
- button pull-ups R5-R8 have value "R" (unset) and weren't fitted; lines float (A/B read "pressed", menu skipped)
  - fix: set R5, R7, R8 to 10k in the schematic
  - firmware uses internal pull-ups for now; GPIO34/35 (SELECT/START) have no internal pulls, need real resistors
  - B on GPIO2 (SW6/R6) is a strapping pin: R6 pull-up blocks download mode, leave R6 unfitted for now
    - fix: move B to a non-strapping GPIO (or drop R6 and rely on the internal pull-up)
- audio BCLK/LRC not routed, only DOUT; I2S can't work
  - I2S driver also drives MCLK on GPIO0 (strapping pin)
- display flex comes in two variants (copper front/back); footprint only matches one, the other shows the panel mirrored/dark
- ST7735S panel RAM is 132x162, visible area at column +2 / row +1 (CONFIG_OFFSETX/Y)
- AP7333 is 300mA, little headroom for wifi bursts + backlight
- d-pad silkscreen/net names don't match physical directions: physical up=GPIO26 (SW_L), down=GPIO33 (SW_R), left=GPIO32 (SW_T), right=GPIO25 (SW_BOT)
  - sdkconfig remapped; rename nets/switches to match

v3 todo:
- power path, so the board runs from USB with no/empty battery (load-sharing charger like MCP73871, or PMOS + schottky between VBUS and battery)
- bigger 3v3 regulator: AP7333 300mA is too small, cant handle the 3.0-4.2v batt
- display FPC - if using it, need better placement not middle of the screen
    - maybe get thicker pads on flexpcb? these 14 thin ones 0.5mm are hell to solder
- audio: route BCLK and LRC to the amp (bodge: wire U4 BCLK pad 6 -> GPIO18, LRC pad 7 -> GPIO27)
  - better solution than stacking daughterboard and filling it with garbgae solder
- battery %: not connected, add charging pin + voltage read? or better chip that reports %? voltage is ass 
- PWM backlight, is wayy too bright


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
