import unittest
import hashlib
from validate_release import validate, APP_SIZE, MIN_APP_HEADROOM, APP_OFFSET, FONT_OFFSET, FLASH_SIZE, RESOURCE_OFFSET

class ReleaseGateTests(unittest.TestCase):
    def setUp(self):
        self.app = bytearray(1024)
        self.app[0] = 0xe9
        self.app[12:14] = bytes([32, 0])
        self.app[32:36] = bytes.fromhex("3254cdab")
        self.app[48:54] = b"1.0.13"
        self.app[80:99] = b"Metalio-E-Ink4-Plus"
        self.full = bytearray(b"\xff" * (FONT_OFFSET + 128))
        self.full[APP_OFFSET:APP_OFFSET+len(self.app)] = self.app
        self.full[FONT_OFFSET:FONT_OFFSET+4] = b"EFNT"
    def test_valid_and_padding(self):
        fonts, resources = validate(bytes(self.full), bytes(self.app), "1.0.13")
        padded = bytes(self.full).ljust(FLASH_SIZE, b"\xff")
        self.assertEqual(fonts, hashlib.sha256(padded[FONT_OFFSET:0xfe4000]).hexdigest())
        self.assertEqual(resources, hashlib.sha256(padded[RESOURCE_OFFSET:FONT_OFFSET]).hexdigest())
    def test_wrong_version(self):
        with self.assertRaisesRegex(ValueError, "version mismatch"):
            validate(self.full, self.app, "1.0.14")
    def test_wrong_chip(self):
        self.app[12] = 9
        with self.assertRaisesRegex(ValueError, "ESP32-S31"):
            validate(self.full, self.app, "1.0.13")
    def test_wrong_project(self):
        self.app[80] = 0
        with self.assertRaisesRegex(ValueError, "wrong project"):
            validate(self.full, self.app, "1.0.13")
    def test_full_mismatch(self):
        self.full[APP_OFFSET+200] ^= 1
        with self.assertRaisesRegex(ValueError, "full/app mismatch"):
            validate(self.full, self.app, "1.0.13")
    def test_missing_fonts(self):
        self.full[FONT_OFFSET] = 0
        with self.assertRaisesRegex(ValueError, "missing font"):
            validate(self.full, self.app, "1.0.13")
    def test_insufficient_headroom(self):
        with self.assertRaisesRegex(ValueError, "size budget"):
            validate(self.full, bytes(APP_SIZE-MIN_APP_HEADROOM+1), "1.0.13")
    def test_truncated_full(self):
        with self.assertRaisesRegex(ValueError, "complete image size"):
            validate(self.full[:APP_OFFSET], self.app, "1.0.13")
class VersionNumberingTests(unittest.TestCase):
    def test_single_number_from_1_1(self):
        from atelier_build_version import build_version, release_tag
        self.assertEqual(build_version("1.0.16"), "1.0.35")          # legacy test builds
        self.assertEqual(release_tag("1.0.16"), "v1.0.35-atelier-test")
        self.assertEqual(build_version("1.1.0"), "1.1.0")            # one number from 1.1.0
        self.assertEqual(release_tag("1.1.0"), "v1.1.0-atelier-test")  # bridge for 1.0.x devices
        self.assertEqual(release_tag("1.1.1"), "v1.1.1")
        self.assertEqual(release_tag("1.2.0"), "v1.2.0")
        for bad in ("1.0.1", "1.1", "1.1.01", "0.9.0"):
            with self.assertRaises(ValueError):
                build_version(bad)

if __name__ == "__main__":
    unittest.main()
