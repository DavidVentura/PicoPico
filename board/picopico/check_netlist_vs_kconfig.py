"""Check that the GPIOs in sdkconfig.defaults.esp32s3 match the nets on the ESP32-S3 module in the schematic, and
that nothing is wired to the pins the module's octal PSRAM uses.

    python3 check_netlist_vs_kconfig.py
"""
import re
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

import sexpdata

THIS_DIR = Path(__file__).parent.resolve()
SCHEMATIC = THIS_DIR / "picopico.kicad_sch"
SDKCONFIG = THIS_DIR / "../../sdkconfig.defaults.esp32s3"
MODULE_REF = "U1"

NET_TO_KCONFIG = {
    "BTN_UP": "GPIO_UP",
    "BTN_DOWN": "GPIO_DOWN",
    "BTN_LEFT": "GPIO_LEFT",
    "BTN_RIGHT": "GPIO_RIGHT",
    "BTN_O": "GPIO_A",
    "BTN_X": "GPIO_B",
    "BTN_SELECT": "GPIO_SELECT",
    "BTN_START": "GPIO_START",
    "LCD_MOSI": "MOSI_GPIO",
    "LCD_SCLK": "SCLK_GPIO",
    "LCD_CS": "CS_GPIO",
    "LCD_DC": "DC_GPIO",
    "LCD_RST": "RESET_GPIO",
    "LCD_BL": "GPIO_BACKLIGHT",
    "I2S_BCLK": "GPIO_I2S_BCLK",
    "I2S_WS": "GPIO_I2S_WS",
    "I2S_DOUT": "GPIO_I2S_DOUT",
    "AMP_EN": "GPIO_AMP_ENABLE",
}
# the N16R8's octal PSRAM is wired to these inside the module, though 35-37 still come out on pads
OCTAL_PSRAM_GPIOS = range(33, 38)
# on the module but not (yet) configurable in the firmware
NOT_IN_FIRMWARE = {"VBAT_SENSE", "CHG_DONE", "CHARGING",
                   "USB_D+", "USB_D-", "UART_TX", "UART_RX", "EN", "GND", "+3.3V"}


@dataclass(frozen=True)
class ModulePin:
    gpio: int
    net: str


def export_netlist(schematic: Path) -> list:
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / "netlist.net"
        subprocess.run(["kicad-cli", "sch", "export", "netlist", "--format", "kicadsexpr", "-o", str(out), str(schematic)],
                       check=True, capture_output=True)
        return sexpdata.loads(out.read_text())


def field(node: list, name: str) -> list:
    for item in node:
        if isinstance(item, list) and item and item[0] == sexpdata.Symbol(name):
            return item
    raise KeyError(name)


def module_pins(netlist: list) -> list[ModulePin]:
    pins = []
    for net in field(netlist, "nets")[1:]:
        net_name = field(net, "name")[1]
        for node in net[1:]:
            if not (isinstance(node, list) and node[0] == sexpdata.Symbol("node")):
                continue
            if field(node, "ref")[1] != MODULE_REF:
                continue
            function = field(node, "pinfunction")[1]
            number = field(node, "pin")[1]
            # KiCad 10 suffixes each pin's name with its number ("IO17_10")
            function = function.removesuffix(f"_{number}")
            match = re.fullmatch(r"IO(\d+)", function)
            if match:
                pins.append(ModulePin(int(match.group(1)), net_name.lstrip("/")))
            elif function in ("TXD0", "RXD0"):
                pins.append(ModulePin({"TXD0": 43, "RXD0": 44}[function], net_name.lstrip("/")))
    return pins


def parse_sdkconfig(path: Path) -> dict[str, int]:
    result = {}
    for line in path.read_text().splitlines():
        match = re.fullmatch(r"CONFIG_(\w+)=(-?\d+)", line.strip())
        if match:
            result[match.group(1)] = int(match.group(2))
    return result


def main():
    pins = module_pins(export_netlist(SCHEMATIC))
    config = parse_sdkconfig(SDKCONFIG)
    problems = []
    for pin in sorted(pins, key=lambda p: p.gpio):
        if pin.net.startswith("unconnected-"):
            continue
        if pin.gpio in OCTAL_PSRAM_GPIOS:
            problems.append(f"GPIO{pin.gpio}: net {pin.net} is on a pin the octal PSRAM uses")
            continue
        if pin.net in NOT_IN_FIRMWARE:
            continue
        if pin.net not in NET_TO_KCONFIG:
            problems.append(f"GPIO{pin.gpio}: net {pin.net} has no Kconfig mapping")
            continue
        option = NET_TO_KCONFIG[pin.net]
        if config.get(option) != pin.gpio:
            problems.append(f"GPIO{pin.gpio}: net {pin.net}, but CONFIG_{option}={config.get(option)}")
    wired = {p.net for p in pins}
    for net, option in NET_TO_KCONFIG.items():
        if net not in wired:
            problems.append(f"CONFIG_{option}: net {net} is not on {MODULE_REF}")
    for problem in problems:
        print(problem)
    if problems:
        sys.exit(1)
    print(f"{len(NET_TO_KCONFIG)} GPIOs match")


main()
