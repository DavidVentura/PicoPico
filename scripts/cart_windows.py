"""Where each ESP chip runs a cart and the firmware's vector page in front of it, as esp/cart_windows.h has the
firmware and the cart linker script map them: the headers are read here for the scripts that place carts and name
their addresses."""
import re
from dataclasses import dataclass
from pathlib import Path

ESP = Path(__file__).resolve().parent.parent / "esp"


def header_constants(header: Path) -> dict[str, int]:
    return {m.group(1): int(m.group(2), 0)
            for m in re.finditer(r"^#define (CART_\w+) (0x[0-9A-Fa-f]+|\d+)\b", header.read_text(), re.M)}


@dataclass(frozen=True)
class CartWindows:
    vector: int
    text: int
    rodata: int
    rodata_max: int
    # how far the image reaches into the text window, and the vector's page
    image_max: int
    page: int

    def in_vector(self, addr: int) -> bool:
        return self.vector <= addr < self.vector + self.page

    def in_text(self, addr: int) -> bool:
        return self.text <= addr < self.text + self.image_max

    def in_rodata(self, addr: int) -> bool:
        return self.rodata <= addr < self.rodata + self.rodata_max


def cart_windows(target: str) -> CartWindows:
    """The windows of the chip ESP-IDF calls target (esp32, esp32s3)."""
    layout = header_constants(ESP / "cart_layout.h")
    windows = header_constants(ESP / f"cart_windows_{target}.h")
    return CartWindows(windows["CART_VECTOR_VADDR"], windows["CART_TEXT_VADDR"], windows["CART_RODATA_VADDR"],
                       windows["CART_RODATA_MAX"], layout["CART_IMAGE_MAX"], layout["CART_PAGE_SIZE"])


def build_target(build: Path) -> str:
    """The chip an ESP-IDF build is for, as its sdkconfig.h names it."""
    found = re.search(r'^#define CONFIG_IDF_TARGET "(\w+)"$', (build / "config" / "sdkconfig.h").read_text(), re.M)
    if found is None:
        raise ValueError(f"{build}'s sdkconfig.h names no target")
    return found.group(1)
