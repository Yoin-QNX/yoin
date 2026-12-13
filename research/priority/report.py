"""Validate the raw serial measurements, print medians and build an offline report."""
import csv
import json
import sys
from collections import Counter, defaultdict
from pathlib import Path
from statistics import median

HERE = Path(__file__).resolve().parent
CASES = ["before31", "after28", "after29", "after30", "after31", "after32",
         "worker31", "fixed31", "reset31", "quiet31", "burst31", "offload31"]


def expected_digest(seed):
    # Apply the linear xorshift transform by repeated squaring over GF(2).
    def step(x):
        x ^= (x << 13) & 0xffffffff
        x ^= x >> 17
        return x ^ ((x << 5) & 0xffffffff)

    def apply(columns, x):
        out = 0
        while x:
            out ^= columns[(x & -x).bit_length() - 1]
            x &= x - 1
        return out

    columns = [step(1 << i) for i in range(32)]
    count = 3_000_000
    while count:
        if count & 1:
            seed = apply(columns, seed)
        columns = [apply(columns, col) for col in columns]
        count >>= 1
    return seed


def summarize(folder):
    expected = {i: expected_digest(i) for i in range(1, 26)}
    groups = defaultdict(list)
    for order in ("forward", "reverse"):
        found = []
        with (folder / f"priority-{order}.csv").open(newline="") as f:
            for row in csv.DictReader(f):
                case = row.pop("mode") + row["caller"]
                r = {key: int(val) for key, val in row.items()}
                found.append((case, r["seq"]))
                if r["digest"] != expected[r["seq"]]:
                    raise ValueError(f"Mismatch in computation for {case} {r['seq']}")
                if (r["second_ns"] > 0) != (case in ("quiet31", "burst31", "offload31")):
                    raise ValueError(f"Inconsistent second request in {case}")
                groups[case].append(r)
        order_cases = CASES if order == "forward" else CASES[::-1]
        if found != [(case, seq) for case in order_cases for seq in expected]:
            raise ValueError(f"Missing, duplicate or out-of-order trials in {order}")
    data = {}
    for key in CASES:
        runs = groups[key]
        fields = ("reply_ns", "probe_ns", "second_ns", "work_end_ns", "release_gap_ns")
        result = {k: median(r[k] for r in runs)/1e6 for k in fields}
        result["priority"] = dict(Counter(r["sampled_priority"] for r in runs))
        result["waits"] = [r["probe_ns"]/1e6 for r in runs]
        data[key] = result
        print(f"{key:10}  reply {result['reply_ns']:.4f} ms   probe {result['probe_ns']:.4f} ms"
              f"   over 1 ms {sum(t>1 for t in result['waits']):2}/50   priority {result['priority']}")
    return data


if __name__ == "__main__":
    results = summarize(Path(sys.argv[1]) if len(sys.argv) > 1 else HERE)
    template = (HERE / "report.html.in").read_text()
    dest = HERE.parents[1] / "build/priority-report.html"
    dest.parent.mkdir(exist_ok=True)
    dest.write_text(template.replace("/*DATA*/", json.dumps(results)))
    print(f"Validated 600 trial records and digests. Open {dest}")
