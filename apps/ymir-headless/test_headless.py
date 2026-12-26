"""End-to-end tests for ymir-headless. No commercial BIOS or disc required."""

from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest


EXE = Path(sys.argv.pop(1)).resolve()


class HeadlessTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        # SH-2 reset vectors and a BRA-to-self loop with a NOP delay slot.
        rom = bytearray(512 * 1024)
        struct.pack_into(">II", rom, 0, 0x20000200, 0x06008000)
        struct.pack_into(">HH", rom, 0x200, 0xAFFE, 0x0009)
        self.bios = self.root / "test bios.bin"
        self.bios.write_bytes(rom)

    def invoke(self, *args, commands="", success=True):
        result = subprocess.run(
            [EXE, "--bios", self.bios, *args], cwd=self.root, input=commands,
            capture_output=True, encoding="utf-8", timeout=30,
        )
        self.assertEqual(result.returncode, 0 if success else 1, result.stderr)
        if not success:
            self.assertIn("ymir-headless:", result.stderr)
        return result.stdout.splitlines()

    def test_batch(self):
        self.assertEqual(self.invoke("--frames", "5", "--no-video"), ["ok 5"])
        self.assertEqual(self.invoke("--frames", "3", "--screenshot", "last.png"), ["ok 3"])
        self.assertEqual((self.root / "last.png").read_bytes()[:8], b"\x89PNG\r\n\x1a\n")

    def test_commands(self):
        lines = self.invoke("--stdio", commands=(
            "screenshot early.png\nstep 2 Start A\nstep 3 BadButton\nstep -1\n"
            "step 1\nscreenshot frame 3.png\nquit\n"
        ))
        self.assertEqual(lines[0], "ready 0")
        for i in (1, 3, 4):
            self.assertTrue(lines[i].startswith("error "), lines)
        self.assertEqual(lines[2], "ok 2")
        self.assertEqual(lines[5:], ["ok 3", "ok 3", "bye 3"])
        self.assertFalse((self.root / "early.png").exists())
        self.assertTrue((self.root / "frame 3.png").is_file())

    def test_no_video_and_eof(self):
        lines = self.invoke("--stdio", "--no-video", commands="step 1\nscreenshot never.png\n")
        self.assertEqual(lines[:2], ["ready 0", "ok 1"])
        self.assertTrue(lines[2].startswith("error "))
        self.assertFalse((self.root / "never.png").exists())

    def test_invalid_arguments(self):
        for count in ("0", "-1", "1.5", "2x", "18446744073709551616"):
            self.invoke("--frames", count, success=False)
        self.invoke("--frames", "1", "--stdio", success=False)
        self.invoke("--frames", "1", "--no-video", "--screenshot", "out.png", success=False)
        self.invoke("--frames", "1", "missing.cue", success=False)
        self.invoke("--frames", "1", "--screenshot", "missing/out.png", success=False)
        self.bios.write_bytes(b"short")
        self.invoke("--frames", "1", success=False)


if __name__ == "__main__":
    unittest.main()
