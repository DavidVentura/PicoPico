"""The RP2040 bridge between the ESP32-S3 and a 720x720 NV3052C RGB panel with an FT6336U touch controller: parts, nets and where they sit on the board.
gen_sch.py and gen_pcb.py both build from this, so the schematic and the board can't disagree."""
from dataclasses import dataclass
from enum import Enum

R_FP = "Resistor_SMD:R_0603_1608Metric"
C_FP = "Capacitor_SMD:C_0603_1608Metric"
C_BIG_FP = "Capacitor_SMD:C_0805_2012Metric"


class Group(Enum):
    MCU = "RP2040"
    FLASH = "QSPI flash and boot"
    CLOCK = "12MHz crystal"
    PANEL = "Panel 40p 0.5mm"
    BACKLIGHT = "Backlight boost"
    HEADER = "Header to the ESP32-S3 and the debug probe"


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

PARTS = {
    "U1": Part("MCU_RaspberryPi:RP2040", "RP2040", "Package_DFN_QFN:QFN-56-1EP_7x7mm_P0.4mm_EP3.2x3.2mm", Group.MCU, 20, 20, -90),
    "C1": Part("Device:C", "10uF", C_BIG_FP, Group.MCU, 20, 14, 0),
    "C2": Part("Device:C", "100nF", C_FP, Group.MCU, 16.5, 14.2, 0),
    "C3": Part("Device:C", "100nF", C_FP, Group.MCU, 24.5, 14.2, 0),
    "C4": Part("Device:C", "100nF", C_FP, Group.MCU, 27.3, 25.8, 0),
    "C5": Part("Device:C", "100nF", C_FP, Group.MCU, 14.9, 25.8, 0),
    "C6": Part("Device:C", "100nF", C_FP, Group.MCU, 18, 25.8, 0),
    "C7": Part("Device:C", "100nF", C_FP, Group.MCU, 26, 16.6, 90),
    "C8": Part("Device:C", "100nF", C_FP, Group.MCU, 14, 21.5, 90),
    "C9": Part("Device:C", "100nF", C_FP, Group.MCU, 24.2, 25.8, 0),
    "C10": Part("Device:C", "100nF", C_FP, Group.MCU, 21.1, 25.8, 0),
    "C22": Part("Device:C", "100nF", C_FP, Group.MCU, 27.5, 14.2, 0),
    "C11": Part("Device:C", "1uF", C_FP, Group.MCU, 26, 19.8, 90),
    "C12": Part("Device:C", "1uF", C_FP, Group.MCU, 26, 23, 90),
    "U2": Part("Memory_Flash:W25Q32JVSS", "W25Q16JVSSIQ", "Package_SO:SOIC-8_5.23x5.23mm_P1.27mm", Group.FLASH, 35.5, 20, 0),
    "C13": Part("Device:C", "100nF", C_FP, Group.FLASH, 35.5, 15.5, 0),
    "R1": Part("Device:R", "1k", R_FP, Group.FLASH, 35.5, 25, 0),
    "JP1": Part("Jumper:SolderJumper_2_Open", "BOOTSEL", "Jumper:SolderJumper-2_P1.3mm_Open_RoundedPad1.0x1.5mm", Group.FLASH, 39, 25, 0),
    "Y1": Part("Device:Crystal_GND24", "ABM8-272-T3 12MHz", "Crystal:Crystal_SMD_3225-4Pin_3.2x2.5mm", Group.CLOCK, 9.5, 23.5, 0),
    "C14": Part("Device:C", "15pF", C_FP, Group.CLOCK, 5, 22.5, 90),
    "C15": Part("Device:C", "15pF", C_FP, Group.CLOCK, 5, 26, 90),
    "R2": Part("Device:R", "1k", R_FP, Group.CLOCK, 11.8, 27, 0),
    "J1": Part("Connector_Generic_MountingPin:Conn_01x40_MountingPin", "FH12-40S-0.5SH(55) bottom contact",
               "Connector_FFC-FPC:Hirose_FH12-40S-0.5SH_1x40-1MP_P0.50mm_Horizontal", Group.PANEL, 21, 5.6, 180),
    "C16": Part("Device:C", "10uF", C_BIG_FP, Group.PANEL, 16.5, 10.4, 0),
    "C17": Part("Device:C", "100nF", C_FP, Group.PANEL, 16.5, 12.4, 0),
    "C18": Part("Device:C", "100nF", C_FP, Group.PANEL, 36.3, 10.5, 0),
    "R3": Part("Device:R", "4.7k", R_FP, Group.PANEL, 39.8, 11, 90),
    "R4": Part("Device:R", "4.7k", R_FP, Group.PANEL, 39.8, 14.5, 90),
    "U3": Part("Driver_LED:TPS61165DBV", "TPS61165DBVR", "Package_TO_SOT_SMD:SOT-23-6", Group.BACKLIGHT, 8, 14, 0),
    "L1": Part("Device:L", "10uH", "Inductor_SMD:L_Sunlord_SWPA4020S", Group.BACKLIGHT, 3.5, 16.5, 0),
    "D1": Part("Diode:SS14", "B5819W", "Diode_SMD:D_SOD-123", Group.BACKLIGHT, 12, 10.6, 0),
    "C19": Part("Device:C", "4.7uF 25V", C_BIG_FP, Group.BACKLIGHT, 3.2, 11.5, 90),
    "C20": Part("Device:C", "1uF 50V", C_BIG_FP, Group.BACKLIGHT, 13.8, 14.5, 90),
    "C21": Part("Device:C", "220nF", C_FP, Group.BACKLIGHT, 8, 17.5, 0),
    # the panel wants 40mA through both LED strings together and the TPS61165 regulates its feedback pin to 0.2V
    "R5": Part("Device:R", "5.1", R_FP, Group.BACKLIGHT, 11.2, 17.5, 0),
    "R6": Part("Device:R", "100k", R_FP, Group.BACKLIGHT, 8, 20, 0),
    "J2": Part("Connector_Generic:Conn_02x08_Odd_Even", "to ESP32-S3 / probe",
               "Connector_PinHeader_2.54mm:PinHeader_2x08_P2.54mm_Vertical", Group.HEADER, 21, 33, 90),
}

BOARD_W = 42.0
BOARD_H = 40.0
CORNER_R = 2.0

GPIO_PINS = {n: str(p) for n, p in zip(range(8), range(2, 10))} | {n: str(p) for n, p in zip(range(8, 16), range(11, 19))} \
    | {16: "27", 17: "28", 18: "29", 19: "30", 20: "31", 21: "32", 22: "34", 23: "35", 24: "36", 25: "37", 26: "38",
       27: "39", 28: "40", 29: "41"}
# RGB565 straight out of one PIO: GP0-15 carry the 16 panel bits from blue's LSB up, the panel's lowest red and blue
# bits (DB12, DB0) are tied low
PANEL_BITS = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 14, 15, 16, 17]
# timing pins follow the data so one PIO program can side-set the clock and set the syncs; the link sits on SPI1's
# slave pins (RX 24, CSn 25, SCK 26)
GPIO_NETS = {gp: f"LCD_DB{bit}" for gp, bit in enumerate(reversed(PANEL_BITS))} | {
    16: "LCD_PCLK", 17: "LCD_DE", 18: "LCD_HSYNC", 19: "LCD_VSYNC",
    20: "LCD_RST", 21: "LCD_CS", 22: "LCD_SCK", 23: "LCD_SDA",
    24: "LINK_MOSI", 25: "LINK_CS", 26: "LINK_CLK", 27: "READY", 28: "BL_CTRL", 29: "SPARE",
}

PANEL_PIN_NETS = {
    1: "BL_A", 2: "BL_K", 3: "BL_K", 4: "GND", 5: "+3.3V", 6: "LCD_RST", 7: NC, 8: NC, 9: "LCD_SDA", 10: "LCD_SCK",
    11: "LCD_CS", 12: "LCD_PCLK", 13: "LCD_DE", 14: "LCD_VSYNC", 15: "LCD_HSYNC",
    **{16 + bit: (f"LCD_DB{bit}" if bit in PANEL_BITS else "GND") for bit in range(18)},
    34: "GND", 35: "TP_INT", 36: "TP_SDA", 37: "TP_SCL", 38: "TP_RST", 39: "+3.3V", 40: "GND",
}
# the panel lies face up beside the board with its contacts on the back of the tail, so they meet the bottom-contact
# connector mirrored: panel pin 1 lands on connector pad 40
PANEL_TO_PAD = {pin: str(41 - pin) for pin in PANEL_PIN_NETS}

HEADER = {
    "1": "+3.3V", "2": "VBL", "3": "GND", "4": "GND", "5": "LINK_CLK", "6": "LINK_CS", "7": "LINK_MOSI", "8": "READY",
    "9": "TP_SDA", "10": "TP_SCL", "11": "TP_INT", "12": "TP_RST", "13": "SWCLK", "14": "SWDIO", "15": "RUN", "16": "SPARE",
}
HEADER_SILK = {"+3.3V": "3V3", "VBL": "VBL", "GND": "GND", "LINK_CLK": "CLK", "LINK_CS": "CS", "LINK_MOSI": "MOSI",
               "READY": "RDY", "TP_SDA": "TSDA", "TP_SCL": "TSCL", "TP_INT": "TINT", "TP_RST": "TRST", "SWCLK": "SWC",
               "SWDIO": "SWD", "RUN": "RUN", "SPARE": "GP29"}


def two(a, b):
    return {"1": a, "2": b}


CONN = {
    "U1": {
        **{p: "+3.3V" for p in ("1", "10", "22", "33", "42", "49", "43", "44", "48")},
        **{GPIO_PINS[gp]: net for gp, net in GPIO_NETS.items()},
        "19": "GND", "20": "XIN", "21": "XOUT", "23": "+1V1", "50": "+1V1", "45": "+1V1",
        "24": "SWCLK", "25": "SWDIO", "26": "RUN", "46": NC, "47": NC,
        "51": "QSPI_SD3", "52": "QSPI_SCLK", "53": "QSPI_SD0", "54": "QSPI_SD2", "55": "QSPI_SD1", "56": "QSPI_SS",
        "57": "GND",
    },
    "C1": two("+3.3V", "GND"),
    **{c: two("+3.3V", "GND") for c in ("C2", "C3", "C4", "C5", "C6", "C7", "C10", "C11", "C22")},
    "C8": two("+1V1", "GND"), "C9": two("+1V1", "GND"), "C12": two("+1V1", "GND"),
    "U2": {"1": "QSPI_SS", "2": "QSPI_SD1", "3": "QSPI_SD2", "4": "GND", "5": "QSPI_SD0", "6": "QSPI_SCLK",
           "7": "QSPI_SD3", "8": "+3.3V"},
    "C13": two("+3.3V", "GND"),
    "R1": two("QSPI_SS", "BOOTSEL"), "JP1": two("BOOTSEL", "GND"),
    "Y1": {"1": "XIN", "2": "GND", "3": "XTAL_OUT", "4": "GND"},
    "C14": two("XIN", "GND"), "C15": two("XTAL_OUT", "GND"),
    # the RP2040 reference design's series resistor keeps the drive into the small crystal down
    "R2": two("XOUT", "XTAL_OUT"),
    "J1": {**{PANEL_TO_PAD[pin]: net for pin, net in PANEL_PIN_NETS.items()}, "MP": "GND"},
    "C16": two("+3.3V", "GND"), "C17": two("+3.3V", "GND"), "C18": two("+3.3V", "GND"),
    "R3": two("+3.3V", "TP_SDA"), "R4": two("+3.3V", "TP_SCL"),
    "U3": {"1": "VBL", "2": "BL_CTRL", "3": "BL_SW", "4": "GND", "5": "BL_COMP", "6": "BL_K"},
    "L1": two("VBL", "BL_SW"),
    "D1": {"2": "BL_SW", "1": "BL_A"},
    "C19": two("VBL", "GND"), "C20": two("BL_A", "GND"), "C21": two("BL_COMP", "GND"),
    "R5": two("BL_K", "GND"),
    # keeps the backlight off while the RP2040 is in reset and its pins float
    "R6": two("BL_CTRL", "GND"),
    "J2": HEADER,
}
