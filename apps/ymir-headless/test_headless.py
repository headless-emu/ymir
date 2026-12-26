"""End-to-end tests for ymir-headless. No commercial BIOS or disc required."""

from pathlib import Path
import json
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


    def debug(self, line):
        status, _, value = line.split(" ", 2)
        self.assertEqual(status, "ok")
        return json.loads(value)

    def test_cpu_breaks(self):
        rom = bytearray(self.bios.read_bytes())
        # Load the address into r1, put 42 in r0, store a byte, read it into r2, loop.
        struct.pack_into(">6H", rom, 0x200, 0xD103, 0xE02A, 0x2100, 0x6210, 0xAFFE, 9)
        struct.pack_into(">I", rom, 0x210, 0x06001000)
        self.bios.write_bytes(rom)
        lines = self.invoke("--stdio", commands=(
            "debug regs\ndebug disasm pc 6\ndebug master until 20000202 1\n"
            "debug watch 06001000 write 1\ndebug read 06001000 1\n"
            "debug watch 06001000 read 1\ndebug read 06001000 1\ndebug istep\n"
            "debug until 2000020A 1\ndebug until 20000210 1\nstep 1\nquit\n"
        ))
        self.assertEqual(self.debug(lines[1])["pc"], "20000200")
        self.assertIn("mov.b r0, @r1", self.debug(lines[2])["instructions"][2])
        for i, reason, pc in [(3, "breakpoint", "20000202"), (4, "watchpoint", "20000204"),
                              (6, "watchpoint", "20000206")]:
            event = self.debug(lines[i])
            self.assertEqual((event["reason"], event["pc"], event["stop_pc"]), (reason, pc, pc))
        self.assertEqual(self.debug(lines[4])["access"], "write")
        self.assertEqual(self.debug(lines[5])["data"], "00")
        self.assertEqual(self.debug(lines[6])["access"], "read")
        self.assertEqual(self.debug(lines[7])["data"], "2A")
        self.assertEqual(self.debug(lines[8])["r2"], "0000002A")
        self.assertTrue(self.debug(lines[9])["delay_slot"])
        self.assertEqual(self.debug(lines[10])["reason"], "limit")
        self.assertEqual(lines[11:], ["ok 2", "bye 2"])

    def test_batch_resume_and_trace(self):
        args = ("--no-video", "--frames", "3")
        self.assertEqual(self.invoke(*args, "--save-state", "boot.ymh"), ["ok 3"])
        self.assertEqual(self.invoke(*args, "--load-state", "boot.ymh"), ["ok 6"])
        result = self.invoke("--no-video", "--stdio", "--load-state", "boot.ymh",
                             commands="debug regs\ndebug trace 2\nquit\n")
        self.assertEqual(result[0], "ready 3")
        pc = self.debug(result[1])["pc"]
        trace = self.debug(result[2])
        self.assertEqual(len(trace["trace"]), 2)
        self.assertTrue(trace["trace"][0].startswith(pc))
        self.assertEqual(trace["pc"], pc)

    def test_slave_execution(self):
        rom = bytearray(self.bios.read_bytes())
        # Request slave power-on through SMPC COMREG, then loop.
        struct.pack_into(">5H", rom, 0x200, 0xD103, 0xE002, 0x2100, 0xAFFE, 9)
        struct.pack_into(">I", rom, 0x210, 0x2010001F)
        self.bios.write_bytes(rom)
        lines = self.invoke("--stdio", commands=(
            "step 1\ndebug slave regs\ndebug slave istep\ndebug slave until 20000208 1\nquit\n"
        ))
        self.assertTrue(self.debug(lines[2])["enabled"])
        self.assertNotEqual(self.debug(lines[2])["pc"], self.debug(lines[3])["pc"])
        self.assertEqual(self.debug(lines[4])["stop_cpu"], "slave")
        self.assertEqual(self.debug(lines[4])["pc"], "20000208")
        self.assertEqual(lines[-1], "bye 1")

    def test_debug_errors(self):
        lines = self.invoke("--stdio", commands=(
            "debug slave regs\ndebug slave istep\ndebug until 201\ndebug disasm 1\n"
            "debug read ffffffff 2\ndebug read 0 4097\ndebug watch 0 bad\n"
            "debug write 06000000 FFzz\ndebug write 060fffff 1234\ndebug write 0 00\n"
            "debug istep 0\ndebug read 06000000 2\nstep 1\nquit\n"
        ))
        self.assertFalse(self.debug(lines[1])["enabled"])
        for line in lines[2:12]:
            self.assertTrue(line.startswith("error "), line)
        self.assertEqual(self.debug(lines[12])["data"], "0000")
        self.assertEqual(lines[-1], "bye 1")

    def test_checkpoint_roundtrip(self):
        lines = self.invoke("--stdio", commands=(
            "step 3\ndebug write 00201000 12345678\ndebug regs\nscreenshot saved.png\n"
            "save menu one.ymh\nstep 2\ndebug write 00201000 DEADBEEF\nsave menu one.ymh\n"
            "load menu one.ymh\ndebug regs\ndebug read 00201000 4\nscreenshot restored.png\n"
        ))
        self.assertEqual(lines[5], "ok 3")
        self.assertTrue(lines[8].startswith("error "))
        self.assertEqual(lines[9], "ok 3")
        self.assertEqual(lines[3], lines[10])
        self.assertEqual(self.debug(lines[11])["data"], "12345678")
        self.assertEqual((self.root / "saved.png").read_bytes(), (self.root / "restored.png").read_bytes())
        again = self.invoke("--stdio", commands="load menu one.ymh\ndebug regs\nstep 1\nquit\n")
        self.assertEqual(again[2], lines[3])
        self.assertEqual(again[-1], "bye 4")
        mismatch = self.invoke("--stdio", "--no-video", commands="load menu one.ymh\n")
        self.assertTrue(mismatch[1].startswith("error "))

    def test_reject_invalid_checkpoint_without_mutation(self):
        self.invoke("--stdio", commands="step 2\nsave good.ymh\n")
        data = bytearray((self.root / "good.ymh").read_bytes())
        (self.root / "short.ymh").write_bytes(data[:64])
        data[-1] ^= 1
        (self.root / "bad.ymh").write_bytes(data)
        rom = bytearray(self.bios.read_bytes())
        rom[-1] ^= 1
        self.bios.write_bytes(rom)
        lines = self.invoke("--stdio", commands=(
            "step 1\ndebug regs\nload short.ymh\nload bad.ymh\nload good.ymh\nload missing.ymh\n"
            "save not-a-state.bin\ndebug regs\nquit\n"
        ))
        for line in lines[3:8]:
            self.assertTrue(line.startswith("error "), line)
        self.assertEqual(lines[2], lines[8])
        self.assertEqual(lines[-1], "bye 1")


if __name__ == "__main__":
    unittest.main()
