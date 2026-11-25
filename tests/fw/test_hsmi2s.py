import contextlib
import io
from pathlib import Path
import sys
import tempfile
import types
import unittest
import unittest.mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import hsmi2s


class FakeSerial:
    def __init__(self, transcript):
        self.transcript = io.BytesIO(transcript)
        self.sent = b""
        self.now = 0

    def read(self, _):
        self.now += 0.125
        return self.transcript.read(13)

    def write(self, data):
        self.sent += data

    def clock(self):
        return self.now


def transcript(seconds, count=11, verdict="CLEAN", reset=0, stopped=0):
    lines = ["> HSMI2S SUITE 2", "LV OK", "HSMI2S START suite=1 cases=11"]
    for i, (load, size, lcd) in enumerate(hsmi2s.CASES[:count], 1):
        ops = 0 if load in ("NONE", "CPU") else 200
        result = verdict if i == count else "CLEAN"
        lines.append(f"> HSMI2S CASE index={i} load={load} bytes={size} seconds={seconds} lcd={lcd} "
                     f"hsm_ops={ops} tokens={ops} samples=88064 expected=88200 underruns=0 idle_pct=60 verdict={result}")
    lines.append(f"HSMI2S END cases={count} stopped={stopped} reset_needed={reset} verdict={verdict}")
    return ("\r\n".join(lines) + "\r\n").encode()


class SuiteTest(unittest.TestCase):
    def run_suite(self, raw, seconds=2):
        fake = FakeSerial(raw)
        log = io.BytesIO()
        rows, end = hsmi2s.suite(fake, seconds, log, fake.clock)
        self.assertEqual(fake.sent, f"\rHSMI2S SUITE {seconds}\r".encode())
        self.assertEqual(log.getvalue(), raw)
        return rows, end

    def test_fragmented_serial_and_table(self):
        rows, end = self.run_suite(transcript(2))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            hsmi2s.print_result(rows, end)
        self.assertIn("MIX", out.getvalue())
        self.assertIn("CLEAN  11/11 cases", out.getvalue())

    def test_latched_audio_ends_early(self):
        rows, end = self.run_suite(transcript(2, 4, "HSM_ONLY_FAULT", reset=1))
        self.assertEqual(len(rows), 4)
        self.assertEqual(end["reset_needed"], "1")

    def test_operator_stop_ends_early(self):
        _, end = self.run_suite(transcript(2, 2, stopped=1))
        self.assertEqual(end["stopped"], "1")

    def test_refusal_and_timeout_keep_log(self):
        for raw, message in ((b"HSMI2S REFUSED reason=wifi\r\n", "reason|wifi"),
                             (b"HSMI2S START suite=1 cases=11\r\n", "timed out")):
            fake = FakeSerial(raw)
            log = io.BytesIO()
            with self.assertRaisesRegex(RuntimeError, message):
                hsmi2s.suite(fake, 2, log, fake.clock)
            self.assertEqual(log.getvalue(), raw)

    def test_corrupt_or_incomplete_suite(self):
        bad = (transcript(2).replace(b"index=2", b"index=9"), transcript(2, 3),
               transcript(2).replace(b"stopped=0", b"stopped=2"))
        for raw in bad:
            with self.assertRaisesRegex(RuntimeError, "out of order|ended early|reset or stop flag"):
                self.run_suite(raw)

    def test_wrong_case_or_hidden_fault(self):
        with self.assertRaisesRegex(RuntimeError, "out of order"):
            self.run_suite(transcript(2).replace(b"load=CMAC", b"load=CTR"))
        with self.assertRaisesRegex(RuntimeError, "ending verdict differs"):
            self.run_suite(transcript(2).replace(b"idle_pct=60 verdict=CLEAN", b"idle_pct=60 verdict=HSM_FAULT", 1))

    def test_exit_code(self):
        for raw, code in ((transcript(2), 0), (transcript(2, 11, "HSM_ONLY_FAULT"), 1),
                          (transcript(2, 4, "CLEAN", reset=1), 1), (transcript(2, 2, stopped=1), 2)):
            port = FakeSerial(raw)
            serial = types.SimpleNamespace(Serial=lambda *_, **__: contextlib.nullcontext(port))
            with tempfile.TemporaryDirectory() as temp, unittest.mock.patch.dict(sys.modules, serial=serial),                     contextlib.redirect_stdout(io.StringIO()):
                out = Path(temp) / "log"
                self.assertEqual(hsmi2s.main(["--port", "COM0", "--seconds", "2", "--out", str(out)]), code)
                self.assertEqual(out.read_bytes(), raw)

    def test_port_is_mandatory(self):
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as result:
            hsmi2s.main(["--seconds", "1"])
        self.assertEqual(result.exception.code, 2)


if __name__ == "__main__":
    unittest.main()
