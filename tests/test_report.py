import copy
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from scripts.report import MODES, ROOT, load, summary, validate


class Measurements(unittest.TestCase):
    def setUp(self):
        self.folder = ROOT / "docs/evidence"
        self.d = load(self.folder, "reset")

    def test_recorded_sweep(self):
        runs = [load(self.folder, n) for n in MODES]
        self.assertIn("240 independently checked CRCs", summary(runs))
        self.assertEqual([d["exit"] for d in runs], [0, 1, 1, 0])
        self.assertEqual(len(load(self.folder, "sdk")["samples"]), 12)

    def test_boundary(self):
        for p, expected in [(29, 0), (30, 10)]:
            rows = [r for r in self.d["samples"] if r[0] == p]
            self.assertEqual(sum(r[3] > 1000000 for r in rows), expected)
            self.assertTrue(all(r[7:9] == [10, p] for r in rows))

    def test_corruption(self):
        for field, bad in [(1, 9), (4, 42), (5, 0), (6, 0), (7, 0), (9, 0)]:
            doc = copy.deepcopy(self.d)
            doc["samples"][0][field] = bad
            with self.subTest(field=field), self.assertRaises(ValueError):
                validate(doc)

    def test_missing_and_duplicate_trials(self):
        for samples in (self.d["samples"][:-1], self.d["samples"] + self.d["samples"][:1]):
            with self.assertRaises(ValueError):
                validate(dict(self.d, samples=samples))

    def test_pid_and_exit(self):
        for changes in (dict(server=self.d["checker"]), dict(exit=0), dict(late=0)):
            with self.assertRaises(ValueError):
                validate(dict(self.d, **changes))
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder/"reset.json").write_bytes((self.folder/"reset.json").read_bytes())
            (folder/"reset.exit").write_text("0")
            with self.assertRaises(ValueError):
                load(folder, "reset")

    def test_exact_budget_is_allowed(self):
        self.d["samples"][0][3] = 1000000
        validate(self.d)
        self.d["samples"][0][3] += 1
        with self.assertRaises(ValueError):
            validate(self.d)
