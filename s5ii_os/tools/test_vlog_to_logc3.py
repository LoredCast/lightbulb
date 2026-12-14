from pathlib import Path
import tempfile
import unittest

from vlog_to_logc3 import convert, write_cube


class LUTTest(unittest.TestCase):
    def test_neutral(self):
        for vlog, expected in ((.125, .092809), (.423311, .391007), (.599118, .570632)):
            for value in convert((vlog,) * 3):
                self.assertAlmostEqual(value, expected, delta=.0001)

    def test_cube(self):
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "VLOGC3.cube"
            write_cube(path)
            tags, size, *rows = path.read_text().splitlines()
        self.assertEqual((tags, size), ("#LUMIXPHOTOSTYLE VLOG", "LUT_3D_SIZE 33"))
        self.assertEqual(len(rows), 33**3)
        for i in range(3):
            values = list(map(float, rows[16 * 33**i].split()))
            self.assertEqual(values.index(max(values)), i)
        for row in rows:
            self.assertTrue(all(0 <= float(v) <= 1 for v in row.split()))

        # Simulate trilinear interpolation on the serialized grid. Bound
        # neutral error in 10-bit code values, separate from camera tests.
        grid = [tuple(map(float, row.split())) for row in rows]
        for code in range(128, 950):
            v = code / 1023
            i = int(32 * v)
            f = 32 * v - i
            rgb = [0., 0., 0.]
            for corner in range(8):
                r, g, b = ((corner >> shift) & 1 for shift in range(3))
                weight = f ** (r+g+b) * (1-f) ** (3-r-g-b)
                sample = grid[i+r + 33*(i+g) + 1089*(i+b)]
                for ch in range(3):
                    rgb[ch] += sample[ch] * weight
            for actual, expected in zip(rgb, convert((v,)*3)):
                self.assertLess(abs(actual - expected) * 1023, .26)
