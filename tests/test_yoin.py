"""Host checks of the published QNX evidence and of the verdict logic.

Every capture in docs/evidence was produced by yoin on QNX 8.0. These tests recompute the
verdicts from the raw trials, so an edited number, a dropped trial or a changed rule fails.
"""
import contextlib
import copy
import io
import json
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import yoin  # noqa: E402

EVIDENCE = yoin.EVIDENCE


def capture(name):
    return yoin.load(EVIDENCE / f"{name}.json")


def trial(d, **values):
    row = [0] * len(yoin.COLUMNS)
    for k, v in values.items():
        row[yoin.COLUMNS.index(k)] = v
    return row


class Evidence(unittest.TestCase):
    def test_every_capture_validates(self):
        files = sorted(EVIDENCE.glob("*.json")) + sorted(EVIDENCE.glob("controls/*.json"))
        files = [f for f in files if f.name != "controls.json"]
        self.assertGreaterEqual(len(files), 17)
        for f in files:
            with self.subTest(f.name):
                yoin.load(f)

    def test_strategy_grid(self):
        runs = yoin.strategies(EVIDENCE)
        self.assertEqual([d["exit"] for d in runs], [0, 1, 1, 0])
        self.assertIn("240 trials, every checksum verified", yoin.summary(runs))

    def test_named_causes(self):
        first, reset, shift = capture("reply-first"), capture("reset"), capture("shift")
        self.assertEqual(yoin.describe_row(first, 0)["cause"], "inherited")
        self.assertEqual(yoin.describe_row(first, 32)["cause"], "boost")
        self.assertEqual(yoin.describe_row(reset, 29)["late"], 0)
        self.assertEqual(yoin.describe_row(reset, 30)["cause"], "boost")
        self.assertEqual(yoin.describe_row(shift, 31)["late"], 0)
        self.assertEqual(yoin.describe_row(shift, 32)["cause"], "boost")

    def test_service_thread_follows_caller(self):
        d = capture("inherit-40")
        self.assertEqual({t[yoin.COLUMNS.index("prio")] for t in d["samples"]}, {40})
        self.assertEqual(d["rows"][0]["cause"], "inherited")

    def test_old_release_delay_missed_a_late_service(self):
        """Regression test for the 200 us default: it passed 1.1 ms of post-reply work."""
        now, old = capture("borderline"), capture("borderline-delay200")
        self.assertEqual((now["exit"], now["delay_us"]), (1, 0))
        # The probe now waits under the budget, but release gap + wait exceeds it: unclear, not OK.
        self.assertEqual(old["delay_us"], 200)
        self.assertIn(old["exit"], (1, 3))
        self.assertLess(old["late"], now["late"])
        self.assertLess(yoin.med_us(old["samples"], "probe_ns"), old["budget_us"])

    def test_unmodified_services_pass(self):
        controls = json.loads((EVIDENCE / "controls.json").read_text())
        self.assertEqual(len(controls), 9)
        self.assertTrue(all(c["exit"] == 0 for c in controls))
        self.assertIn("QPP", " ".join(c["service"] for c in controls))


class Tampering(unittest.TestCase):
    def setUp(self):
        self.d = copy.deepcopy(capture("reset"))

    def test_changed_fields(self):
        for col, bad in [("trial", 9), ("second_ns", 42), ("crc32", 1), ("probe_ns", 9_000_000),
                         ("collected_ns", 1)]:
            d = copy.deepcopy(self.d)
            d["samples"][0][yoin.COLUMNS.index(col)] = bad
            with self.subTest(col), self.assertRaises(ValueError):
                yoin.validate(d)

    def test_missing_and_duplicate_trials(self):
        for samples in (self.d["samples"][:-1], self.d["samples"] + self.d["samples"][:1]):
            with self.assertRaises(ValueError):
                yoin.validate(dict(self.d, samples=samples))

    def test_verdict_and_cause_must_match_trials(self):
        for change in (dict(exit=0), dict(late=0), dict(server=self.d["checker"])):
            with self.assertRaises(ValueError):
                yoin.validate(dict(self.d, **change))
        d = copy.deepcopy(self.d)
        d["rows"][4]["cause"] = "inherited"
        with self.assertRaises(ValueError):
            yoin.validate(d)
        d = copy.deepcopy(self.d)  # erase the boost from the /proc snapshots of row 30
        for t in d["samples"]:
            if t[0] == 30:
                t[yoin.COLUMNS.index("prio")] = 10
        with self.assertRaises(ValueError):
            yoin.validate(d)

    def test_guest_exit_status_must_match(self):
        with TemporaryDirectory() as tmp:
            (Path(tmp) / "reset.json").write_text(json.dumps(self.d))
            (Path(tmp) / "reset.exit").write_text("0")
            with self.assertRaises(ValueError):
                yoin.load(Path(tmp) / "reset.json")

    def test_budget_is_inclusive(self):
        d = copy.deepcopy(capture("worker"))
        col = yoin.COLUMNS.index("probe_ns")
        d["samples"][0][col] = d["budget_us"] * 1000
        d["samples"][0][yoin.COLUMNS.index("gap_ns")] = 0
        yoin.validate(d)
        d["samples"][0][col] += 1
        with self.assertRaises(ValueError):
            yoin.validate(d)


class Causes(unittest.TestCase):
    """The rules that turn one /proc snapshot into a named cause."""

    d = {"threads": True, "budget_us": 1000, "probe": 30, "first": 31, "cpu": 0}

    def cause(self, late=True, **kw):
        values = dict(probe_ns=2_000_000 if late else 10_000, tid=1, cpu=0, receiving=0)
        values.update(kw)
        return yoin.cause(self.d, trial(self.d, **values))

    def test_inherited_from_first_caller(self):
        self.assertEqual(self.cause(prio=31, real=31), "inherited")

    def test_server_boost_needs_a_sender_and_no_receiver(self):
        self.assertEqual(self.cause(priority=30, prio=30, real=10), "boost")
        self.assertEqual(self.cause(priority=30, prio=30, real=10, receiving=1), "raised")
        self.assertEqual(self.cause(prio=35, real=10), "raised")

    def test_own_priority(self):
        self.assertEqual(self.cause(prio=40, real=40), "own")

    def test_late_without_a_service_thread_ahead(self):
        self.assertEqual(self.cause(prio=10, real=10), "other")
        self.assertEqual(self.cause(tid=0), "other")

    def test_busy_on_another_cpu_is_unclear(self):
        self.assertEqual(self.cause(late=False, prio=31, real=31, cpu=1, elsewhere=1), "elsewhere")

    def test_no_proc_access(self):
        self.assertEqual(yoin.cause(dict(self.d, threads=False),
                                    trial(self.d, probe_ns=2_000_000)), "unknown")

    def test_late_release_makes_trial_unclear(self):
        d = dict(self.d, samples=[])
        t = trial(d, probe_ns=10_000, gap_ns=1_500_000)
        self.assertEqual(yoin.row_verdict(dict(d, delay_us=0), [t])[:2], (0, 1))
        near = trial(d, probe_ns=800_000, gap_ns=300_000)
        self.assertEqual(yoin.row_verdict(d, [near])[:2], (0, 1))
        fine = trial(d, probe_ns=800_000, gap_ns=100_000)
        self.assertEqual(yoin.row_verdict(d, [fine])[:2], (0, 0))


class Compare(unittest.TestCase):
    @staticmethod
    def partial_run(counts):
        """Combine matching trials in memory to exercise partly late rows."""
        run, fast = capture("reply-first"), capture("worker")
        for i, (priority, trial_id, *_) in enumerate(run["samples"]):
            if priority in counts and trial_id >= counts[priority]:
                run["samples"][i] = fast["samples"][i]
        for row in run["rows"]:
            row["late"] = counts.get(row["priority"], row["late"])
        run["late"] = sum(r["late"] for r in run["rows"])
        return yoin.validate(run)

    def test_already_late_row_worsens_in_cli(self):
        with TemporaryDirectory() as tmp:
            before = Path(tmp) / "before.json"
            before.write_text(json.dumps(self.partial_run({0: 1})))
            for flags in ([], ["--markdown"]):
                output = io.StringIO()
                with self.subTest(flags=flags), contextlib.redirect_stdout(output):
                    code = yoin.main(["compare", str(before), str(EVIDENCE / "reply-first.json"), *flags])
                    self.assertEqual(code, 1)
                    self.assertIn("REGRESSION", output.getvalue())
                    self.assertIn("one caller (1/10 → 10/10)", output.getvalue())
                    self.assertNotIn("New late rows", output.getvalue())

    def test_one_more_miss_fails_even_if_total_improves(self):
        before = self.partial_run({30: 1})
        after = self.partial_run({30: 2, 32: 1})
        self.assertLess(after["late"], before["late"])
        result = yoin.compare(before, after)
        self.assertTrue(result["regression"])
        self.assertEqual(result["new_late"], [])
        self.assertEqual(result["worsened"], [30])

    def test_partial_improvement_and_unchanged_rows_pass(self):
        after = self.partial_run({0: 1})
        for before in (capture("reply-first"), after):
            result = yoin.compare(before, after)
            self.assertFalse(result["regression"])
            self.assertEqual(result["fixed"], [])

    def test_regression_and_fix(self):
        base = capture("reply-after-work")
        bad = yoin.compare(base, capture("reply-first"))
        self.assertTrue(bad["regression"])
        self.assertEqual(bad["new_late"], [0, 28, 29, 30, 31, 32])
        self.assertFalse(yoin.compare(base, capture("worker"))["regression"])
        self.assertEqual(yoin.compare(base, capture("reset"))["new_late"], [30, 31, 32])
        text = yoin.compare_text(bad, base, markdown=True)
        self.assertIn("Regression", text)
        self.assertIn("inherited", text)

    def test_refuses_different_settings(self):
        with self.assertRaises(ValueError):
            yoin.compare(capture("reset"), capture("shift"))

    def test_cli_exit_codes(self):
        e = str(EVIDENCE)
        cases = [(("reply-after-work", "reply-first"), 1), (("reply-after-work", "worker"), 0),
                 (("reset", "shift"), 2)]
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            for (a, b), code in cases:
                self.assertEqual(yoin.main(["compare", f"{e}/{a}.json", f"{e}/{b}.json"]), code)

if __name__ == "__main__":
    unittest.main()
