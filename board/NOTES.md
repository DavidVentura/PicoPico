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
  - BC817-16 (have 25) low-side on LED-K, 1k base (or 3-4x 10k in parallel), 47k base->GND so it stays off at boot
  - backlight is 2x15mA @ 3.2V: from 3v3 there's ~no headroom for a series resistor; LED-A from VBAT via ~33R is properly limited but dims as batt drains (could compensate duty from VBAT adc)

v3 ideas (undecided):
- MCU: ESP32-S3-WROOM-1-N16R8 (was N8R2)
  - octal PSRAM: 80MHz DDR x8 = 160MB/s peak vs 40MB/s for quad (N8R2 or current WROVER-E); game speed is partly bound
    by cache misses to PSRAM/flash, so quad on S3 would only gain the LX7 core (~20%/clock) and the split I/D caches
  - N8R2 only has 2MB PSRAM (WROVER-E maps 4MB); cart downloads are held whole in PSRAM and big carts' tables live there
  - octal PSRAM eats GPIO33-37: 35/36/37 are on the module's pads but unusable -> LCD_BL, LCD_MOSI, LCD_SCLK must move
    (check_netlist_vs_kconfig.py flags anything on them); IO3-7, IO15-17 are free
  - not the "V" (R8V/R16V) variants: 1.8V PSRAM puts GPIO47/48 (SELECT, DOWN) at 1.8V
  - 120MHz octal is experimental in ESP-IDF (temperature limits); plan on 80MHz
  - 16MB flash: room for a much bigger carts partition than the current 4MB layout
  - still xtensa (LX7), same toolchain/AOT output; idf.py set-target esp32s3 + redo gpio numbers
  - native USB serial/jtag on GPIO19 (D-) / GPIO20 (D+): flashing w/ auto-reset, monitor, openocd/gdb -> drop CH340C + auto-reset transistors (also fixes RX/TX inversion)
  - if firmware dies early / USB disappears, need GPIO0 low on reset: put START on GPIO0, keep EN reset button or pad
  - strapping pins: GPIO0, 3, 45, 46; flash on 26-32
- RTC: BM8563ESA (PCF8563 clone, SOP-8 1.27mm) + 32.768kHz crystal; SW1 cuts power, so the S3's own RTC loses time when off
  - not the EMA: that's MSOP-8 (0.65mm); confirm the package on the LCSC listing before ordering
  - VDD straight from the cell on the battery side of SW1 (1.0-5.5V, <1uA) + 100nF; no regulator
  - pins: 1 OSCI, 2 OSCO, 3 INT (leave open), 4 VSS, 5 SDA, 6 SCL, 7 CLKOUT (leave open), 8 VDD
  - crystal right next to OSCI/OSCO, short traces, ground pour under; check the datasheet for load caps (PCF8563 has
    the OSCO cap built in, OSCI cap optional for trimming)
  - SDA/SCL to two free GPIOs, pull-ups (4.7k-10k) to 3V3: when off, the lines sit low through the unpowered pull-ups
  - firmware: read at boot -> settimeofday, write after each SNTP sync, VL bit set = time invalid
- USB-C: 16-pin USB2 receptacle (6-pin power-only has no D+/D-)
  - separate 5.1k pulldown on CC1 and CC2 each, else C-to-C chargers give no power
  - both D+ pads to D+, both D- to D-, SBU unconnected; through-hole shell legs
  - 0.5mm center pads: stencil + paste + hot air
- charger: TP4056 (ESOP-8, 1.27mm) instead of STC4054 (SOT-23-5 0.95mm was hard)
  - RPROG ~2.4k = ~500mA; CHRG/STDBY open drain -> gpio for charging status
  - power path: PMOS (SOT-23) + schottky (SOD-123), avoid MCP73871 (QFN-20)
  - or keep STC4054 with SOT-23-5_HandSoldering footprint
- 3v3: buck w/ 100% duty-cycle mode, e.g. TLV62569 (SOT-23-5, 2A) instead of AP7333
  - near empty it passes batt straight through: below ~3.4V output follows batt, S3 module ok down to 3.0V, ST7735 lower
  - one inductor + few caps; handles wifi bursts
  - buck-boost (TPS630xx etc) only gains the 3.4->3.0V tail and is all QFN/WCSP
  - efficiency vs LDO is only ~5% (LDO is ~85-88% averaged over a LiPo discharge); gain is current headroom + no sag
  - fallback: LDL1117S33R (have 10, SOT-223, 1.2A), sags under ~3.5V batt like any LDO
- battery cutoff: cell's own PCM (DW01-type, check under tape) cuts at ~2.4-2.5V, too deep for cell life
  - VBAT divider (2x 1M + ~100nF on adc pin) for battery % and firmware cutoff: warn ~3.3V, deep sleep ~3.2V
  - optional hw backup: 3-pin SOT-23 voltage detector (~3.0-3.1V, with hysteresis) driving buck EN
  - SW1 already cuts +BATT from the load; only charger BAT pin remains (~uA)
  - R10 (charger PROG) value is unset "R" in schematic
- battery life (1100mAh): now ~8-12h est (CH340C on 3v3 also draws on batt); v3 w/ backlight PWM ~30% + frame pacing/PM ~15-20h
- audio: NS4168 on main board, no daughterboard (I2S w/ built-in DAC, class-D mono, ESOP-8 1.27mm, no MCLK)
  - plain NS4168 (B/C suffixes on aliexpress are other parts: NS4150B etc); LCSC C910588 for genuine nsiway
  - VDD 3.0-5.5V -> run from VBAT, not 3v3; 10uF + 100nF decoupling, CTRL resistor selects L/R/shutdown (check datasheet)
  - route BCLK, LRC, DOUT; current i2s config (philips, no mclk) works as is
  - software volume with a max cap (speaker can't take full amp output), drop the pot
  - speaker: 8 ohm 0.5-1W, rectangular cavity/box speaker (15x11, 20x15) sounds fuller than bare 20mm round
- exposed pads (NS4168, TP4056): big via under pad, solder from back, or paste
- display: keep 'B' panel (0.5mm plug-in tail w/ stiffener) + 10p 0.5mm dual-contact (top+bottom) ZIF connector
  - handles both copper-side flex variants, no heat on flex, long tail allows placement off-center
  - alternative maybe-parallel: 'D'/'E' panels are parallel with 1mm pads (solderable directly)
    - check if flex exposes IM0-2: if so strap to 4-wire SPI, keep current driver
    - true parallel ok on S3: spare gpio, dedicated LCD_CAM peripheral (no conflict with I2S audio); ~8 extra traces, no real gain since SPI push is already async DMA
  - 'A' is 0.8mm solder tail, worse than D/E
- assembly: hand-solder all 5, buy stencil (fab setup fee not worth it for 5)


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
