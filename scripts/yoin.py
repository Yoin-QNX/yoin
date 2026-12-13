#!/usr/bin/env python3
"""Host side of Yoin: validate captures from QNX, compare two runs, build the report.

  yoin.py validate FILE...          recompute every verdict from the raw trials
  yoin.py compare BEFORE AFTER      fail (exit 1) if AFTER adds late probes; --markdown for a PR
  yoin.py summary [DIR]             the four recorder strategies side by side
  yoin.py report [DIR] [-o HTML]    self-contained interactive report
"""
import argparse
import json
import sys
import zlib
from functools import lru_cache
from pathlib import Path
from statistics import median

ROOT = Path(__file__).resolve().parents[1]
EVIDENCE = ROOT / "docs/evidence"
COLUMNS = ("priority trial reply_ns probe_ns second_ns gap_ns crc32 collected_ns "
           "tid prio real state cpu receiving elsewhere").split()
CAUSES = ("clear", "inherited", "boost", "raised", "own", "other", "elsewhere", "unknown")
STRATEGIES = ("reply-after-work", "reply-first", "reset", "worker")
RUNNING, READY = 1, 2


@lru_cache(maxsize=4096)
def reference_crc(trial, kib):
    block = bytes((17 * trial + j + (trial >> 8) * (j + 1)) % 256 for j in range(32))
    return zlib.crc32(block * (kib * 32))


def cause(d, row):
    """Mirror of classify() in src/yoin.c."""
    s = dict(zip(COLUMNS, row))
    late = s["probe_ns"] > d["budget_us"] * 1000
    if not d["threads"]:
        return "unknown" if late else "clear"
    ahead = s["tid"] and s["prio"] >= d["probe"] and s["cpu"] == d["cpu"]
    if not ahead:
        return "other" if late else ("elsewhere" if s["elsewhere"] else "clear")
    if s["prio"] > s["real"]:
        boost = s["priority"] and s["prio"] == s["priority"] and s["receiving"] == 0
        return "boost" if boost else "raised"
    return "inherited" if s["prio"] == d["first"] else "own"


def rows(d):
    """Group samples by second-caller priority (0 = single caller) in run order."""
    out = {}
    for r in d["samples"]:
        out.setdefault(r[0], []).append(r)
    return out


def row_verdict(d, trials):
    limit = d["budget_us"] * 1000
    late = [t for t in trials if t[3] > limit]
    # A task released at the reply waits at most gap + probe; beyond the budget we cannot tell.
    unclear = [t for t in trials if t[3] <= limit and (t[5] + t[3] > limit or cause(d, t) == "elsewhere")]
    if late:
        counts = {}
        for t in late:
            counts[cause(d, t)] = counts.get(cause(d, t), 0) + 1
        best = "clear"
        for c in CAUSES[1:]:
            if counts.get(c, 0) > counts.get(best, 0) or (best == "clear" and counts.get(c)):
                best = c
    else:
        best = "elsewhere" if unclear and any(cause(d, t) == "elsewhere" for t in trials) else "clear"
    return len(late), len(unclear), best


def validate(d):
    if d.get("tool") != "yoin" or d.get("version") != 2 or d["columns"] != list(COLUMNS):
        raise ValueError("not a Yoin v2 capture")
    if d["server"] == d["checker"] or min(d["checker"], d["server"]) <= 0:
        raise ValueError("checker and service must be distinct live processes")
    if d["cpu"] == d["caller_cpu"] or not (1 <= d["trials"] <= 1000) or d["budget_us"] <= 0:
        raise ValueError("bad run configuration")
    if (d["low"], d["high"]) != (0, 0) and not 2 <= d["low"] <= d["high"] <= 63:
        raise ValueError("bad second-caller range")
    order = [0] + (list(range(d["low"], d["high"] + 1)) if d["low"] else [])
    expected = [(p, i) for p in order for i in range(d["trials"])]
    if [tuple(r[:2]) for r in d["samples"]] != expected:
        raise ValueError("incomplete or out-of-order trials")
    for r in d["samples"]:
        if len(r) != len(COLUMNS) or any(type(v) is not int or v < 0 for v in r):
            raise ValueError("malformed trial")
        s = dict(zip(COLUMNS, r))
        if not s["reply_ns"] or bool(s["second_ns"]) != bool(s["priority"]):
            raise ValueError("inconsistent timings")
        if s["gap_ns"] < d["delay_us"] * 1000:
            raise ValueError("probe released before the configured delay")
        if d["op"] == "demo":
            if s["crc32"] != reference_crc(s["trial"], d["kib"]):
                raise ValueError("checksum does not match the host reference")
            if s["collected_ns"] < s["reply_ns"] + s["gap_ns"] + s["probe_ns"]:
                raise ValueError("result collected before the probe ran")
    late = unclear = 0
    for k, (p, trials) in enumerate(rows(d).items()):
        n_late, n_unclear, c = row_verdict(d, trials)
        want = {"priority": p, "late": n_late, "unclear": n_unclear, "cause": c}
        if d["rows"][k] != want:
            raise ValueError(f"row {p}: capture says {d['rows'][k]}, trials say {want}")
        late += n_late
        unclear += n_unclear
    code = 1 if late else 3 if unclear else 0
    if (d["late"], d["unclear"], d["exit"]) != (late, unclear, code):
        raise ValueError("trials disagree with the overall verdict")
    return d


def load(path):
    path = Path(path)
    d = validate(json.loads(path.read_text()))
    status = path.with_suffix(".exit")
    if status.exists() and int(status.read_text()) != d["exit"]:
        raise ValueError(f"{path.name}: guest exit status disagrees with the capture")
    return d


def med_us(trials, col):
    return median(t[COLUMNS.index(col)] for t in trials) / 1000


def describe_row(d, p):
    trials = rows(d)[p]
    late, unclear, c = row_verdict(d, trials)
    holder = next((t for t in trials if cause(d, t) == c and t[8]), None)
    return {"priority": p, "reply_us": med_us(trials, "reply_ns"),
            "probe_us": med_us(trials, "probe_ns"), "late": late, "unclear": unclear,
            "trials": len(trials), "cause": c,
            "holder": f"t{holder[8]} P{holder[9]}" if holder and (late or unclear) else ""}


def compare(before, after):
    keys = "probe first trials budget_us cpu caller_cpu delay_us low high".split()
    diff = [k for k in keys if before[k] != after[k]]
    if diff:
        raise ValueError("runs used different settings: " + ", ".join(diff))
    b, a = rows(before), rows(after)
    out = {"before": [describe_row(before, p) for p in b],
           "after": [describe_row(after, p) for p in a]}
    # Equal trial counts make each row comparable. Improvements at another
    # priority must never cancel out an increase here.
    out.update(new_late=[], worsened=[], fixed=[])
    for old, new in zip(out["before"], out["after"]):
        if new["late"] > old["late"]:
            key = "worsened" if old["late"] else "new_late"
            out[key].append(new["priority"])
        elif old["late"] and not new["late"]:
            out["fixed"].append(new["priority"])
    became_unclear = after["exit"] == 3 and before["exit"] == 0
    out["regression"] = bool(out["new_late"] or out["worsened"]) or became_unclear
    return out


def label(p):
    return "one caller" if p == 0 else f"second at P{p}"


def compare_text(c, before, markdown=False):
    b0, a0 = c["before"][0], c["after"][0]
    speed = b0["reply_us"] / a0["reply_us"] if a0["reply_us"] else 0
    lines = []
    budget = before["budget_us"]
    head = "REGRESSION" if c["regression"] else "NO NEW LATE PROBES"
    if markdown:
        lines += [f"### Yoin: {head.lower().capitalize()}", "",
                  f"Probe P{before['probe']} on CPU {before['cpu']}, budget {budget} µs, "
                  f"{before['trials']} trials per row.", "",
                  "| Row | Reply before | Reply after | Probe before | Probe after | Late after | Cause |",
                  "| --- | ---: | ---: | ---: | ---: | ---: | --- |"]
        for o, r in zip(c["before"], c["after"]):
            lines.append(f"| {label(r['priority'])} | {o['reply_us']:.0f} µs | {r['reply_us']:.0f} µs"
                         f" | {o['probe_us']:.0f} µs | {r['probe_us']:.0f} µs"
                         f" | {r['late']}/{r['trials']} | {r['cause'] if r['late'] else ''} |")
    else:
        lines += [f"Yoin compare | probe P{before['probe']} | budget {budget} us",
                  "  row            reply us (before > after)   probe us (before > after)   late"]
        for o, r in zip(c["before"], c["after"]):
            lines.append(f"  {label(r['priority']):<14} {o['reply_us']:9.1f} > {r['reply_us']:<9.1f}"
                         f"       {o['probe_us']:9.1f} > {r['probe_us']:<9.1f}       "
                         f"{o['late']:>2} > {r['late']:<2} {r['cause'] if r['late'] else ''}")
    summary = (f"{head}: reply {b0['reply_us']:.0f} → {a0['reply_us']:.0f} µs"
               f" ({speed:.0f}× faster)" if speed >= 1.5 else
               f"{head}: reply {b0['reply_us']:.0f} → {a0['reply_us']:.0f} µs")
    summary += f"; probe {b0['probe_us']:.0f} → {a0['probe_us']:.0f} µs."
    if c["new_late"]:
        summary += " New late rows: " + ", ".join(label(p) for p in c["new_late"]) + "."
    if c["worsened"]:
        changes = [
            f"{label(new['priority'])} ({old['late']}/{old['trials']} → {new['late']}/{new['trials']})"
            for old, new in zip(c["before"], c["after"]) if new["priority"] in c["worsened"]
        ]
        summary += " More late probes for " + ", ".join(changes) + "."
    lines += ["", summary]
    return "\n".join(lines)


def strategies(folder):
    return [load(Path(folder) / f"{name}.json") for name in STRATEGIES]


def summary(runs):
    base = runs[0]
    pr = list(rows(base))
    lines = [f"Yoin | yoin-recorder | QNX 8.0 | probe P{base['probe']} | budget {base['budget_us']} us",
             f"First pair: medians with one caller. Grid: late probes per {base['trials']} trials.",
             "Strategy           Reply us   Probe us " + "".join(f"{p or 'one':>5}" for p in pr)
             + "  Cause"]
    for d in runs:
        r0 = describe_row(d, 0)
        late = [row_verdict(d, t)[0] for t in rows(d).values()]
        causes = sorted({describe_row(d, p)["cause"] for p in pr if describe_row(d, p)["late"]})
        lines.append(f"{d['target']:<18} {r0['reply_us']:9.1f} {r0['probe_us']:10.1f} "
                     + "".join(f"{n:5}" for n in late) + "  " + (", ".join(causes) or "-"))
    checked = sum(len(d["samples"]) for d in runs)
    lines.append(f"{checked} trials, every checksum verified on QNX and on this host")
    return "\n".join(lines)


def report(folder, output):
    runs = strategies(folder)
    extras = {}
    for name in ("shift", "inherit-40", "controls"):
        p = Path(folder) / f"{name}.json"
        if p.exists():
            extras[name] = json.loads(p.read_text()) if name == "controls" else load(p)
    data = {"runs": runs, "extras": extras,
            "target": (Path(folder) / "target.txt").read_text() if (Path(folder) / "target.txt").exists() else ""}
    html = (ROOT / "src/report.html").read_text()
    payload = json.dumps(data, separators=(",", ":")).replace("<", "\\u003c")
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(html.replace("/*DATA*/null", payload))
    return output


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    v = sub.add_parser("validate")
    v.add_argument("files", nargs="+", type=Path)
    c = sub.add_parser("compare")
    c.add_argument("before", type=Path)
    c.add_argument("after", type=Path)
    c.add_argument("--markdown", action="store_true")
    s = sub.add_parser("summary")
    s.add_argument("folder", nargs="?", type=Path, default=EVIDENCE)
    r = sub.add_parser("report")
    r.add_argument("folder", nargs="?", type=Path, default=EVIDENCE)
    r.add_argument("-o", "--output", type=Path, default=ROOT / "build/report.html")
    args = ap.parse_args(argv)
    try:
        if args.cmd == "validate":
            for f in args.files:
                d = load(f)
                print(f"{f}: valid, {len(d['samples'])} trials, exit {d['exit']}")
        elif args.cmd == "compare":
            before, after = load(args.before), load(args.after)
            result = compare(before, after)
            print(compare_text(result, before, args.markdown))
            return 1 if result["regression"] else 0
        elif args.cmd == "summary":
            print(summary(strategies(args.folder)))
        elif args.cmd == "report":
            print(f"Open {report(args.folder, args.output)}")
    except (ValueError, KeyError, FileNotFoundError) as e:
        print(f"yoin.py: {e}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
