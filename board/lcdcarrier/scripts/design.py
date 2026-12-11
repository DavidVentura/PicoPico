"""A carrier for a Raspberry Pi Pico that drives a 720x720 RGB panel (NV3052C or ST7701S, FT6336U touch): the panel's
40-pin connector, its backlight boost, and sockets the Pico plugs into. gen_sch.py and gen_pcb.py both build from this,
so the schematic and the board can't disagree."""
from dataclasses import dataclass
from enum import Enum

R_FP = "Resistor_SMD:R_1206_3216Metric_Pad1.30x1.75mm_HandSolder"
C_FP = "Capacitor_SMD:C_1206_3216Metric_Pad1.33x1.80mm_HandSolder"
SOCKET_FP = "Connector_PinSocket_2.54mm:PinSocket_1x20_P2.54mm_Vertical"


class Group(Enum):
    PICO = "Raspberry Pi Pico sockets"
    PANEL = "Panel 40p 0.5mm"
    BACKLIGHT = "Backlight boost"
    HEADER = "Header to the ESP32-S3"


@dataclass(frozen=True)
class Part:
    lib_id: str
    value: str
    footprint: str
    group: Group
    # where the centre of its pads sits, in mm from the board's top-left corner, and its rotation in degrees
    x: float
    y: float
    rot: float


NC = None

BOARD_W = 70.0
BOARD_H = 54.0
CORNER_R = 2.0

# the Pico lies with its USB port to the east, so its pins 1-20 form the row facing the panel connector, pin 1 at the
# east end, and pins 21-40 the far row, pin 21 at the west end
PICO_X = 35.0
PICO_Y = 33.0
PICO_ROW_GAP = 17.78
PICO_W = 21.0
PICO_L = 51.0

PARTS = {
    "J2": Part("Connector_Generic:Conn_01x20", "Pico pins 1-20", SOCKET_FP, Group.PICO, PICO_X, PICO_Y - PICO_ROW_GAP / 2, -90),
    "J3": Part("Connector_Generic:Conn_01x20", "Pico pins 21-40", SOCKET_FP, Group.PICO, PICO_X, PICO_Y + PICO_ROW_GAP / 2, 90),
    # centred over the Pico's data pins so the fan-out is even both ways
    "J1": Part("Connector_Generic_MountingPin:Conn_01x40_MountingPin", "FH12-40S-0.5SH(55) bottom contact",
               "Connector_FFC-FPC:Hirose_FH12-40S-0.5SH_1x40-1MP_P0.50mm_Horizontal", Group.PANEL, 33, 5.6, 180),
    # the backlight, panel-supply and reset parts sit beside the connector's pin-1 end, where their pads are; the
    # timing lines pass below them on their way round the Pico's west end
    "D1": Part("Diode:SS14", "B5819W", "Diode_SMD:D_SOD-123", Group.BACKLIGHT, 14, 2.2, 180),
    "C6": Part("Device:C", "1uF 50V", C_FP, Group.BACKLIGHT, 18.4, 5.4, 90),
    "L1": Part("Device:L", "10uH", "Inductor_SMD:L_Sunlord_SWPA4020S", Group.BACKLIGHT, 8.5, 4.2, 0),
    "C5": Part("Device:C", "10uF", C_FP, Group.BACKLIGHT, 3.5, 5, 90),
    "U1": Part("Driver_LED:TPS61165DBV", "TPS61165DBVR", "Package_TO_SOT_SMD:SOT-23-6", Group.BACKLIGHT, 13.2, 7.6, 180),
    "R4": Part("Device:R", "5.1", R_FP, Group.BACKLIGHT, 16.7, 10.9, 90),
    "C7": Part("Device:C", "220nF", C_FP, Group.BACKLIGHT, 9, 9.5, 90),
    "R5": Part("Device:R", "100k", R_FP, Group.BACKLIGHT, 6.2, 10, 90),
    "R3": Part("Device:R", "10k", R_FP, Group.PANEL, 5.5, 13.8, 0),
    "C4": Part("Device:C", "1uF", C_FP, Group.PANEL, 11.5, 13.8, 0),
    "C2": Part("Device:C", "100nF", C_FP, Group.PANEL, 21.5, 13.8, 0),
    # the touch pull-ups and the other panel-supply caps sit by the connector's far end, above the touch lines
    "C1": Part("Device:C", "10uF", C_FP, Group.PANEL, 49.5, 4.5, 90),
    "C3": Part("Device:C", "100nF", C_FP, Group.PANEL, 52.3, 4.5, 90),
    "R1": Part("Device:R", "4.7k", R_FP, Group.PANEL, 55.1, 4.5, 90),
    "R2": Part("Device:R", "4.7k", R_FP, Group.PANEL, 57.9, 4.5, 90),
    # the link's CLK and MOSI pins sit straight below GP26 and GP27
    "J4": Part("Connector_Generic:Conn_01x12", "to ESP32-S3", "Connector_PinHeader_2.54mm:PinHeader_1x12_P2.54mm_Vertical",
               Group.HEADER, 42.62, 47.5, 90),
}

# the Pico's physical pin of each GPIO it brings out
PICO_GPIO_PIN = {0: 1, 1: 2, 2: 4, 3: 5, 4: 6, 5: 7, 6: 9, 7: 10, 8: 11, 9: 12, 10: 14, 11: 15, 12: 16, 13: 17, 14: 19,
                 15: 20, 16: 21, 17: 22, 18: 24, 19: 25, 20: 26, 21: 27, 22: 29, 26: 31, 27: 32, 28: 34}
PICO_GND_PINS = (3, 8, 13, 18, 23, 28, 33, 38)
PICO_POWER = {36: "+3.3V", 39: "VSYS", 30: NC, 35: NC, 37: NC, 40: NC}

# RGB565: the panel's lowest red and blue bits (DB12, DB0) are tied low
PANEL_BITS = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 14, 15, 16, 17]
# the data runs east to west along the Pico's near row while the panel's bits run west to east along the connector,
# so GP15 carries the lowest bit and every trace fans out without crossing; PIO reverses the bits as it shifts them
# out. The timing and panel-SPI pins wrap round the Pico's west end onto the far row, which reverses their order,
# and HSYNC/VSYNC and DE/PCLK each sit on adjacent pins for PIO's set and side-set
GPIO_NETS = {gp: f"LCD_DB{PANEL_BITS[15 - gp]}" for gp in range(16)} | {
    16: "LCD_HSYNC", 17: "LCD_VSYNC", 18: "LCD_DE", 19: "LCD_PCLK",
    20: "LCD_CS", 21: "LCD_SCK", 22: "LCD_SDA",
    26: "LINK_CLK", 27: "LINK_MOSI", 28: "LINK_CS",
}

PICO_PIN_NETS = {PICO_GPIO_PIN[gp]: net for gp, net in GPIO_NETS.items()} | {p: "GND" for p in PICO_GND_PINS} | PICO_POWER

PANEL_PIN_NETS = {
    1: "BL_A", 2: "BL_K", 3: "BL_K", 4: "GND", 5: "+3.3V", 6: "LCD_RST", 7: NC, 8: NC, 9: "LCD_SDA", 10: "LCD_SCK",
    11: "LCD_CS", 12: "LCD_PCLK", 13: "LCD_DE", 14: "LCD_VSYNC", 15: "LCD_HSYNC",
    **{16 + bit: (f"LCD_DB{bit}" if bit in PANEL_BITS else "GND") for bit in range(18)},
    34: "GND", 35: "TP_INT", 36: "TP_SDA", 37: "TP_SCL", 38: "TP_RST", 39: "+3.3V", 40: "GND",
}
# the panel lies face up beside the board with its contacts on the back of the tail, so they meet the bottom-contact
# connector mirrored: panel pin 1 lands on connector pad 40
PANEL_TO_PAD = {pin: str(41 - pin) for pin in PANEL_PIN_NETS}

# the touch lines wrap round the Pico's east end and land on the east end of the header
HEADER = {
    "1": "VSYS", "2": "GND", "3": "BL_CTRL", "4": "LINK_CLK", "5": "LINK_MOSI", "6": "GND", "7": "LINK_CS",
    "8": "TP_INT", "9": "TP_SDA", "10": "TP_SCL", "11": "GND", "12": "TP_RST",
}
HEADER_SILK = {"GND": "GND", "LINK_CLK": "CLK", "LINK_MOSI": "MOSI", "LINK_CS": "CS", "BL_CTRL": "BL",
               "TP_RST": "TRST", "TP_SCL": "TSCL", "TP_SDA": "TSDA", "TP_INT": "TINT", "VSYS": "VSYS"}


def two(a, b):
    return {"1": a, "2": b}


CONN = {
    "J2": {str(p): PICO_PIN_NETS[p] for p in range(1, 21)},
    "J3": {str(p - 20): PICO_PIN_NETS[p] for p in range(21, 41)},
    "J1": {**{PANEL_TO_PAD[pin]: net for pin, net in PANEL_PIN_NETS.items()}, "MP": "GND"},
    "C1": two("+3.3V", "GND"), "C2": two("+3.3V", "GND"), "C3": two("+3.3V", "GND"),
    # the Pico has no pin to spare for the panel's reset, so it gets a power-on pulse here and a software reset after
    "R3": two("+3.3V", "LCD_RST"), "C4": two("LCD_RST", "GND"),
    "R1": two("+3.3V", "TP_SDA"), "R2": two("+3.3V", "TP_SCL"),
    "U1": {"1": "VSYS", "2": "BL_CTRL", "3": "BL_SW", "4": "GND", "5": "BL_COMP", "6": "BL_K"},
    "L1": two("VSYS", "BL_SW"),
    "D1": {"2": "BL_SW", "1": "BL_A"},
    "C5": two("VSYS", "GND"), "C6": two("BL_A", "GND"), "C7": two("BL_COMP", "GND"),
    # the panel wants 40mA through both LED strings together and the TPS61165 regulates its feedback pin to 0.2V
    "R4": two("BL_K", "GND"),
    # keeps the backlight off until the ESP drives the line
    "R5": two("BL_CTRL", "GND"),
    "J4": HEADER,
}
