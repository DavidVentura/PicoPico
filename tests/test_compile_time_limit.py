"""scripts/compile_native_carts.py: a compile that runs past the time limit fails, naming the step it was in."""
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parent.parent / "scripts"

SLOW_COMPILE = f'''
import sys
from pathlib import Path
sys.path.insert(0, {str(SCRIPTS)!r})
import compile_native_carts
import lbw.compile


def parse_forever(src):
    while True:
        pass


compile_native_carts.COMPILE_TIME_LIMIT = 1
lbw.compile.parse = parse_forever
with compile_native_carts.time_limited(Path("slow.p8")):
    compile_native_carts.compile_cart(None, "", [])
'''


class TimeLimit(unittest.TestCase):
    def test_a_compile_past_the_limit_fails_with_the_step_it_was_in(self):
        with tempfile.TemporaryDirectory() as directory:
            script = Path(directory) / "slow_compile.py"
            script.write_text(SLOW_COMPILE)
            run = subprocess.run([sys.executable, str(script)], capture_output=True, text=True, timeout=60)
        self.assertEqual(run.returncode, 1)
        self.assertIn("in parse_forever", run.stderr)
        self.assertTrue(run.stderr.rstrip().endswith("compile of slow.p8 exceeded 1s in slow_compile.parse_forever"),
                        run.stderr)


if __name__ == "__main__":
    unittest.main()
