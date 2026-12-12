import json
import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import tempfile
import unittest

from signalfit import catalog, check, header

QPP = Path("catalogs/qpp.json")
ORIGINAL = Path("readers/original.csv")
FIXED = Path("readers/qpp.csv")
INTENT = Path("readers/dashboard.json")


def codes(report):
    return {r["name"]: [issue["code"] for issue in r["issues"]]
            for r in report["rows"] if r["issues"]}


class CatalogTests(unittest.TestCase):
    def test_layout_changes_meaning_of_valid_signal(self):
        left = check(ORIGINAL, QPP, "left", INTENT)
        right = check(ORIGINAL, QPP, "right", INTENT)
        self.assertEqual(codes(left), {"left_temperature": ["TYPE"]})
        self.assertEqual(codes(right), {"left_temperature": ["TYPE"], "driver_door": ["INTENT"]})
        self.assertEqual(left["rows"][0]["actual"], right["rows"][0]["actual"])
        self.assertEqual(right["rows"][1]["actual"]["datatype"], "double")

    def test_driver_side_is_required(self):
        for reader in [ORIGINAL, FIXED]:
            report = check(reader, QPP, "unknown", INTENT)
            self.assertEqual(codes(report)["driver_door"], ["LAYOUT"])
            with self.assertRaises(ValueError):
                header(report)

    def test_qpp_both_sides(self):
        for side in ["left", "right"]:
            report = check(FIXED, QPP, side, INTENT)
            self.assertTrue(report["passed"])
            self.assertIn(f'Row1/{side.title()}/IsOpen", "boolean", bool, 1', header(report))
            self.assertIn('Temperature", "double", double, 8', header(report))

    def test_other_releases(self):
        v3 = Path("catalogs/vss3.json")
        self.assertTrue(check(ORIGINAL, v3, "left", INTENT)["passed"])
        self.assertEqual(codes(check(FIXED, v3, "left", INTENT)), {"left_temperature": ["TYPE"]})
        for version in (4, 6):
            source = Path(f"catalogs/vss{version}.json")
            result = check(FIXED, source, "right", INTENT)
            expected = {"driver_door": ["MISSING"], "left_temperature": ["MISSING"]}
            if version == 6:
                expected["trip_distance"] = ["TYPE", "UNIT"]
            self.assertEqual(codes(result), expected)
            self.assertEqual(result["failures"], len(expected))

    def test_duplicate_and_malformed_metadata(self):
        for data in (b'{}', b'{"A": {}, "A": {}}', b'{"A": {"datatype":0}}',
                     b'{"format":"qpp-metadata-v1","signals":{}}', b'{"A":{"children":[]}}'):
            with self.subTest(data=data), self.assertRaises(ValueError):
                catalog(data)

    def test_cli_exit_codes_and_header_refusal(self):
        def cli(reader, fmt):
            return subprocess.run([sys.executable, "signalfit.py", reader, QPP,
                                   "--intent", INTENT, "--driver", "right", "--format", fmt],
                                  capture_output=True, text=True)
        self.assertEqual(cli(FIXED, "text").returncode, 0)
        bad = cli(ORIGINAL, "header")
        self.assertEqual(bad.returncode, 1)
        self.assertEqual(bad.stdout, "")
        self.assertIn("INTENT", bad.stderr)
        self.assertEqual(json.loads(cli(ORIGINAL, "json").stdout)["failures"], 2)
        self.assertEqual(cli("no-such-reader", "text").returncode, 2)

    def test_invalid_reader_definitions_and_missing_requirements(self):
        with tempfile.TemporaryDirectory() as tmp:
            reader = Path(tmp) / "reader.csv"
            start = "name,path,datatype,unit\n"
            speed = "speed,Vehicle/Speed,float,km/h\n"
            for row in ("", speed * 2, "x,../Speed,float,", "x,/root,float,",
                        "x,Speed?text,float,", "x,Speed,float", "x,Speed,string,"):
                reader.write_text(start + row)
                with self.subTest(row=row), self.assertRaises(ValueError):
                    check(reader, QPP, "right", INTENT)
            reader.write_text(start + speed)
            result = check(reader, QPP, "right", INTENT)
            self.assertEqual(result["failures"], 3)
            self.assertEqual(codes(result)["driver_door"], ["OMITTED"])


class ReaderTests(unittest.TestCase):
    """Exercise generated C with ordinary files bearing the expected QPP names."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.mount = Path(tmp.name)
        self.binary = self.mount / "reader"
        self.snapshot = self.mount / "snapshot.json"
        self.report = check(FIXED, QPP, "right", INTENT)
        self.values = {}
        self.metadata = {}
        packed = {"driver_door": ("?", True), "speed": ("f", 75),
                  "left_temperature": ("d", 21.5), "trip_distance": ("f", 10.25)}
        for row in self.report["rows"]:
            name = row["name"]
            leaf = self.mount / row["resolved"]
            leaf.parent.mkdir(parents=True, exist_ok=True)
            f = leaf.with_name(leaf.name + "?datatype=" + row["datatype"])
            fmt, value = packed[name]
            f.write_bytes(struct.pack("=" + fmt, value))
            self.values[name] = f
            meta = leaf.with_name("." + leaf.name + ".metadata")
            meta.write_text(json.dumps(dict(row["actual"], description="a" * 4500)))
            self.metadata[name] = meta
        self.compile_reader()

    def compile_reader(self):
        (self.mount / "bindings.h").write_text(header(self.report))
        subprocess.run([*shlex.split(os.environ.get("CC", "cc")), "-std=c11",
                        "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror",
                        "-I", self.mount, "src/reader.c", "-o", self.binary], check=True)

    def invoke(self, mode):
        return subprocess.run([self.binary, mode, self.mount], capture_output=True, timeout=5)

    def test_typed_values(self):
        result = self.invoke("--read")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [
            b"driver_door = true", b"left_temperature = 21.5",
            b"trip_distance = 10.25", b"speed = 75"])

    def test_width_and_boolean_failures(self):
        for size in (0, 3, 5, 10):
            self.values["speed"].write_bytes(bytes(size))
            result = self.invoke("--read")
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b"expected 4 bytes", result.stderr)
        self.values["driver_door"].write_bytes(b"\x02")
        self.assertIn(b"invalid boolean", self.invoke("--read").stderr)

    def test_capture_round_trip_and_drift(self):
        capture = self.invoke("--metadata")
        self.assertEqual(capture.returncode, 0, capture.stderr)
        self.snapshot.write_bytes(capture.stdout)
        report = check(FIXED, self.snapshot, "right", INTENT)
        self.assertTrue(report["passed"])
        self.assertEqual(report["kind"], "capture")
        obj = json.loads(capture.stdout)
        obj["signals"]["Vehicle/Speed"]["unit"] = "mph"
        del obj["signals"]["Vehicle/TripMeterReading"]
        self.snapshot.write_text(json.dumps(obj))
        self.assertEqual(codes(check(FIXED, self.snapshot, "right", INTENT)),
                         {"speed": ["UNIT"], "trip_distance": ["UNCHECKED"]})

    def test_missing_or_empty_metadata_fails(self):
        path = self.metadata["left_temperature"]
        path.write_bytes(b"")
        self.assertNotEqual(self.invoke("--metadata").returncode, 0)
        path.unlink()
        self.assertNotEqual(self.invoke("--metadata").returncode, 0)

    def test_shared_signal_emits_one_metadata_key(self):
        self.report["rows"].append(dict(self.report["rows"][0], name="second_indicator"))
        self.compile_reader()
        capture = self.invoke("--metadata")
        self.assertEqual(capture.returncode, 0, capture.stderr)
        self.assertEqual(len(catalog(capture.stdout)[1]), 4)
