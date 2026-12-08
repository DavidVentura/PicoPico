"""scripts/profile_symbols.py: crediting the profiler's sampled program counters to the functions they were in."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
from profile_symbols import AddressMap, MappedCart, Symbols, by_function, function_at  # noqa: E402

ESP32 = AddressMap.of_target("esp32")
ESP32S3 = AddressMap.of_target("esp32s3")

# from the firmware's `nm -n`: neither function starts on a 16-byte boundary
FIRMWARE = Symbols("""\
         U abort
3ffc7e90 b site_caches
40000000 T _WindowOverflow4
4000c2c8 T memcpy
4008df70 T rt_rmethod_call
4008e08c T rt_register_sites
4008e098 T rt_get_field
4008e124 T rt_get_site
4008fa4c T esp_cpu_unstall
4008fa9c T esp_cpu_wait_for_intr
4008faa4 T esp_clk_slowclk_cal_get
""")

CART = MappedCart(Symbols("""\
00000000 T run_main
00000040 t f76_anon
00000052 t rt_truthy
"""), 0x40390000)


class FunctionAt(unittest.TestCase):
    def test_an_instruction_is_credited_to_its_own_function_when_the_next_starts_in_its_block(self):
        self.assertEqual(function_at(0x4008e092, ESP32, FIRMWARE, CART), "rt_register_sites")
        self.assertEqual(function_at(0x4008e094, ESP32, FIRMWARE, CART), "rt_register_sites")
        self.assertEqual(function_at(0x4008e098, ESP32, FIRMWARE, CART), "rt_get_field")
        self.assertEqual(function_at(0x4008e09b, ESP32, FIRMWARE, CART), "rt_get_field")

    def test_waiting_for_an_interrupt_is_idle(self):
        # esp_cpu_wait_for_intr's waiti, which shares its 16-byte block with esp_cpu_unstall's end
        self.assertEqual(function_at(0x4008fa9f, ESP32, FIRMWARE, CART), "esp_cpu_wait_for_intr")
        self.assertEqual(function_at(0x4008fa97, ESP32, FIRMWARE, CART), "esp_cpu_unstall")

    def test_cart_code_is_named_from_where_the_cart_is_mapped(self):
        self.assertEqual(function_at(0x40390052, ESP32, FIRMWARE, CART), "cart:rt_truthy")
        self.assertEqual(function_at(0x40390051, ESP32, FIRMWARE, CART), "cart:f76_anon")
        self.assertEqual(function_at(0x40390051, ESP32, FIRMWARE, None), "cart:?")

    def test_vector_stubs_and_rom(self):
        self.assertEqual(function_at(0x40380010, ESP32, FIRMWARE, CART), "vector stubs")
        self.assertEqual(function_at(0x4000c2d0, ESP32, FIRMWARE, CART), "ROM:memcpy")

    def test_the_esp32s3_maps_carts_at_the_top_of_its_flash_bus(self):
        cart = MappedCart(CART.symbols, 0x43f90000)
        self.assertEqual(function_at(0x43f90052, ESP32S3, FIRMWARE, cart), "cart:rt_truthy")
        self.assertEqual(function_at(0x43f80010, ESP32S3, FIRMWARE, cart), "vector stubs")
        self.assertEqual(function_at(0x4000c2d0, ESP32S3, FIRMWARE, cart), "ROM:memcpy")
        # its IRAM starts where the ESP32's ROM would still be
        self.assertEqual(function_at(0x4008e098, ESP32S3, FIRMWARE, cart), "rt_get_field")
        self.assertEqual(function_at(0x40390052, ESP32S3, FIRMWARE, cart), "esp_clk_slowclk_cal_get")

    def test_data_and_undefined_symbols_name_no_code(self):
        self.assertEqual(Symbols("""\
         U abort
40000000 T first
40000008 d table
""").name(0x4000000c), "first")


class ByFunction(unittest.TestCase):
    def test_samples_sum_by_function(self):
        samples = {(0x4008e092, 1): 3, (0x4008e098, 1): 5, (0x4008e0a1, 1): 7, (0x4008fa9f, 1): 100,
                   (0x4008fa95, 1): 1, (0x40390044, 1): 2, (0x40390052, 1): 4}
        self.assertEqual(by_function(samples, ESP32, FIRMWARE, {1: CART}), {
            "rt_register_sites": 3, "rt_get_field": 12, "esp_cpu_wait_for_intr": 100, "esp_cpu_unstall": 1,
            "cart:f76_anon": 2, "cart:rt_truthy": 4})

    def test_a_cart_address_is_named_from_the_cart_of_its_generation(self):
        other = MappedCart(Symbols("00000000 T title\n"), 0x40390000)
        samples = {(0x40390044, 1): 2, (0x40390044, 2): 5, (0x4008e098, 2): 1}
        self.assertEqual(by_function(samples, ESP32, FIRMWARE, {1: CART, 2: other}),
                         {"cart:f76_anon": 2, "cart:title": 5, "rt_get_field": 1})


if __name__ == "__main__":
    unittest.main()
