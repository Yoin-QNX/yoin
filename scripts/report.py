"""Validate a QEMU sweep and render the comparison from recorded measurements."""
import argparse
import json
import zlib
from functools import lru_cache
from pathlib import Path
from statistics import median

ROOT = Path(__file__).resolve().parents[1]
MODES = ("reply-after-work", "reply-first", "reset", "worker")
COLUMNS = "priority trial reply_ns probe_ns second_ns gap_ns crc32 before after collected_ns".split()


@lru_cache(maxsize=1000)
def reference(trial):
    block = bytes((17*trial + j + (trial >> 8)*(j+1)) % 256 for j in range(32))
    return zlib.crc32(block * 16384)


def validate(d):
    if d["version"] != 1 or d["columns"] != COLUMNS:
        raise ValueError("Unknown capture format")
    if d["server"] == d["checker"] or min(d["checker"], d["server"]) <= 0:
        raise ValueError("Need distinct live PIDs")
    if d["cpu"] == d["caller_cpu"] or not (1 <= d["trials"] <= 1000 and d["budget_us"] > 0):
        raise ValueError("Bad run configuration")
    if (d["low"], d["high"]) != (0, 0) and not 2 <= d["low"] <= d["high"] <= 63:
        raise ValueError("Bad second caller range")
    priorities = [0] + (list(range(d["low"], d["high"]+1)) if d["low"] else [])
    order = [(p, i) for p in priorities for i in range(d["trials"])]
    if [tuple(row[:2]) for row in d["samples"]] != order:
        raise ValueError("Incomplete or out-of-order capture")
    late = 0
    for row in d["samples"]:
        if len(row) != len(COLUMNS) or any(type(i) is not int or i < 0 for i in row):
            raise ValueError("Malformed sample")
        p, i, reply, wait, second, gap, crc, before, after, collected = row
        if not reply or bool(second) != bool(p) or gap < d["delay_us"]*1000:
            raise ValueError("Inconsistent timestamps")
        if d["demo"] and (crc != reference(i) or collected < reply + gap + wait):
            raise ValueError("Wrong CRC or result timing")
        if d["tid"] and not (before and after):
            raise ValueError("Missing priority sample")
        late += wait > d["budget_us"]*1000
    if late != d["late"] or d["exit"] != int(late > 0):
        raise ValueError("Probe samples disagree with verdict")


def load(folder, name):
    d = json.loads((folder / f"{name}.json").read_text())
    validate(d)
    if d["exit"] != int((folder / f"{name}.exit").read_text()):
        raise ValueError(f"{name} process exit disagrees with JSON")
    expected = {"sdk": "myname", "shift": "reset"}.get(name, name)
    if d["name"] != expected or d["demo"] != (name != "sdk"):
        raise ValueError(f"Unexpected service in {name}")
    if name == "sdk" and (d["low"], d["high"], d["trials"]) != (29, 31, 3):
        raise ValueError("Incomplete SDK sweep")
    return d


def summary(runs):
    baseline = runs[0]
    keys = "low high first probe tid budget_us delay_us cpu caller_cpu trials".split()
    for d in runs:
        if any(d[k] != baseline[k] for k in keys):
            raise ValueError("Unequal configurations")
    threshold = baseline["budget_us"] * 1000
    priorities = [0, *range(baseline["low"], baseline["high"]+1)]
    lines = ["After the Reply  |  QNX 8.0  |  Probe P%d  |  %d us budget" %
             (baseline["probe"], baseline["budget_us"]),
             "First pair: medians without a second caller. Grid: late probes per %d trials." %
             baseline["trials"],
             "Service             Reply us   Probe us  " +
             "".join(f"{p or 'none':>5}" for p in priorities) + "  Exit"]
    for d in runs:
        first = d["samples"][:d["trials"]]
        med = [median(row[k] for row in first) / 1000 for k in (2, 3)]
        counts = [sum(row[3] > threshold for row in d["samples"] if row[0] == p)
                  for p in priorities]
        lines.append(f"{d['name']:<18} {med[0]:9.1f} {med[1]:10.1f}  " +
                     "".join(f"{n:5}" for n in counts) + f"  {d['exit']:4}")
    lines.append(f"{sum(len(d['samples']) for d in runs)} independently checked CRCs")
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path, nargs="?", default=ROOT/"docs/evidence")
    parser.add_argument("--output", type=Path, default=ROOT/"build/report.html")
    parser.add_argument("--test", action="store_true")
    args = parser.parse_args()
    runs = [load(args.folder, name) for name in MODES]
    print("\n" + summary(runs))
    if args.test or (args.folder/"sdk.json").exists():
        sdk = load(args.folder, "sdk")
        print(f"SDK sample: {len(sdk['samples'])} validated trials")
    template = (ROOT/"src/report.html").read_text()
    args.output.parent.mkdir(exist_ok=True, parents=True)
    args.output.write_text(template.replace("/*DATA*/", json.dumps(runs).replace("<", "\\u003c")))
    print(f"Open {args.output}")
    if args.test:
        # Assert ordering of medians. Every individual outlier stays in the report.
        shift = load(args.folder, "shift")
        if shift["probe"] != 32:
            raise ValueError("Expected second reset sweep at probe priority 32")
        cases = dict(zip(MODES, runs), shift=shift)

        def delayed(mode, p):
            d = cases[mode]
            return median(r[3] for r in d["samples"] if r[0] == p) > d["budget_us"]*1000

        for mode, p, expected in [("reply-after-work", 0, False), ("reply-first", 0, True),
                                  ("reset", 29, False), ("reset", 30, True), ("worker", 32, False),
                                  ("shift", 30, False), ("shift", 31, False), ("shift", 32, True)]:
            if delayed(mode, p) != expected:
                raise SystemExit(f"Timing pattern changed for {mode} at {p}. Inspect raw samples.")
        print("Verified the reset threshold moved from priority 30 to 32.")


if __name__ == "__main__":
    main()
