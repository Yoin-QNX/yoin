#!/usr/bin/env python3
"""Run Yoin on QNX 8.0 in QEMU and collect the evidence on the host.

  run.py demo                 the four recorder strategies, summary and report
  run.py test                 demo + diagnosis checks, timing audit, unmodified services,
                              input errors; asserts the expected pattern
  run.py gate --before CMD --after CMD -- YOIN-ARGS
                              CI gate: run YOIN-ARGS against two service versions and
                              fail when the second adds late probes
Results go to a new build/run.* folder. Load ~/qnx800/qnxsdp-env.sh first.
"""
import argparse
import json
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import yoin  # noqa: E402
from session import ROOT, Session, build_image  # noqa: E402

STRATEGY_ARGS = "--demo"
# Unmodified services shipped with QNX 8.0, the QNX manual sample and QNX's open-source QPP.
CONTROLS = [
    ("procnto /dev/null", "/dev/null --write 65536", None),
    ("procnto /dev/zero", "/dev/zero --read 65536", None),
    ("procnto shared memory", "/dev/shmem/yoin.bin --write 1048576", "touch /dev/shmem/yoin.bin"),
    ("random /dev/urandom", "/dev/urandom --read 4096", None),
    ("devb-eide QNX6 file", "/data/yoin.bin --write 1048576", "touch /data/yoin.bin"),
    ("pipe FIFO", "/data/yoin.fifo --write 4096",
     "mkfifo /data/yoin.fifo; cat /data/yoin.fifo > /dev/null &"),
    ("devc-pty terminal", "/dev/ttyp0 --write 1024", "cat /dev/ptyp0 > /dev/null &"),
    ("QNX manual name_attach server", "myname --request 040200002a000000 --second 040200002b000000",
     "on -C 0 sdk-sample -s > /dev/null &"),
    ("QPP signal service (binary topic)", "/dev/qpp/vehicle/frame --write 65536",
     "qpp & sleep 0.5; mkdir -p /dev/qpp/vehicle; "
     "echo AAAA > '/dev/qpp/vehicle/frame?datatype=binary,text'"),
]
BAD_INPUTS = ["missing --request 01", "rec --request xx", "rec --demo --budget 0",
              "rec --demo --range 42:9", "rec --demo --cpu 1", "rec --request 00",
              "/dev/null --demo", "rec --read 10", "/dev/null --write 10 --read 10"]


class Run:
    def __init__(self, session, out):
        self.s, self.out = session, out
        self.console = []

    def sh(self, command, timeout=120, quiet=False):
        text, status = self.s.run(command, timeout)
        self.console.append(f"# {command}\n{text}\n[exit {status}]")
        if not quiet and text:
            print(text)
        return text, status

    def yoin(self, name, args, expect=None):
        guest = "/tmp/" + name.replace("/", "-") + ".json"
        _, status = self.sh(f"yoin {args} --json {guest}")
        if status == 2 or (expect is not None and status != expect):
            raise SystemExit(f"yoin {args} exited {status}, expected {expect}")
        text, s2 = self.s.run(f"cat {guest}")
        if s2:
            raise SystemExit(f"could not read {guest}")
        path = self.out / f"{name}.json"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text.strip() + "\n")
        path.with_suffix(".exit").write_text(f"{status}\n")
        return yoin.load(path)

    def strategies(self):
        for i, mode in enumerate(yoin.STRATEGIES):
            self.sh(f"yoin-recorder {mode} --{mode} & sleep 0.3")
            self.yoin(mode, f"{mode} {STRATEGY_ARGS}")

    def save_console(self):
        (self.out / "console.txt").write_text("\n".join(self.console) + "\n")


def new_out():
    (ROOT / "build").mkdir(exist_ok=True)
    return Path(tempfile.mkdtemp(prefix="run.", dir=ROOT / "build"))


def qpp_binary():
    exe = ROOT / "build/qpp/qpp/nto/x86_64/o/qpp"
    if not exe.exists():
        subprocess.run([str(ROOT / "scripts/qpp.sh")], check=True, cwd=ROOT)
    lib = subprocess.run(["sh", "-c", 'find "$QNX_TARGET/x86_64" -name libjson.so.1 | head -1'],
                         capture_output=True, text=True, check=True).stdout.strip()
    return [f"bin/qpp={exe}", f"lib/libjson.so.1={lib}"]


def demo(test=False):
    build_image(test=test, extra=qpp_binary() if test else ())
    out = new_out()
    print(f"Serial log and measurements in {out.relative_to(ROOT)}")
    with Session(out / "serial.log") as s:
        r = Run(s, out)
        info, _ = r.sh("uname -a; pidin info", quiet=True)
        (out / "target.txt").write_text(info.rstrip() + "\n")
        print(info.splitlines()[0])
        r.strategies()
        if test:
            run_tests(r)
        r.save_console()
    print("\n" + yoin.summary(yoin.strategies(out)))
    if test:
        check_expectations(out)
    print(f"Open {yoin.report(out, ROOT / 'build/report.html').relative_to(ROOT)}")
    return out


def run_tests(r):
    print("\n== Diagnosis: move the probe above the boosted priority")
    r.yoin("shift", "reset --demo --probe 32", expect=1)
    print("\n== Diagnosis: the service thread follows the caller's priority")
    r.yoin("inherit-40", "reply-first --demo --first 40 --range 0:0 --trials 5", expect=1)
    print("\n== Timing audit: 1.1 ms of post-reply work, probe released at 0 and 200 us")
    r.yoin("borderline", "reply-first --demo --kib 140 --range 0:0")
    r.yoin("borderline-delay200", "reply-first --demo --kib 140 --range 0:0 --delay 200")
    print("\n== Unmodified services")
    controls = []
    for i, (label, args, setup) in enumerate(CONTROLS):
        if setup:
            r.sh(setup, quiet=True)
        d = r.yoin(f"controls/{i}", f"{args} --trials 5", expect=0)
        rows = list(yoin.rows(d).values())
        controls.append({"service": label, "args": args, "server": d["server"],
                         "exit": d["exit"], "trials": len(d["samples"]),
                         "reply_us": yoin.med_us(rows[0], "reply_ns"),
                         "max_probe_us": max(t[3] for t in d["samples"]) / 1000})
    (r.out / "controls.json").write_text(json.dumps(controls, indent=1) + "\n")
    print("\n== Input errors must exit 2")
    for bad in BAD_INPUTS:
        _, status = r.sh(f"yoin {bad}", quiet=True)
        if status != 2:
            raise SystemExit(f"expected exit 2 for: yoin {bad}")
    print(f"{len(BAD_INPUTS)} rejected")


def check_expectations(out):
    """The pattern the codelab teaches, asserted on the medians of this run."""
    runs = dict(zip(yoin.STRATEGIES, yoin.strategies(out)))
    runs["shift"] = yoin.load(out / "shift.json")
    want = [("reply-after-work", 0, False, "clear"), ("reply-first", 0, True, "inherited"),
            ("reset", 29, False, "clear"), ("reset", 30, True, "boost"),
            ("worker", 32, False, "clear"), ("shift", 31, False, "clear"),
            ("shift", 32, True, "boost")]
    for name, p, late, c in want:
        row = yoin.describe_row(runs[name], p)
        if (row["probe_us"] > runs[name]["budget_us"]) != late or (late and row["cause"] != c):
            raise SystemExit(f"Pattern changed: {name} at {p}: {row}")
    d40 = yoin.load(out / "inherit-40.json")
    if {t[9] for t in d40["samples"]} != {40}:
        raise SystemExit("Service thread did not follow the caller to priority 40")
    b0, b200 = yoin.load(out / "borderline.json"), yoin.load(out / "borderline-delay200.json")
    m0, m200 = (yoin.med_us(d["samples"], "probe_ns") for d in (b0, b200))
    if not (m0 > 1000 and m200 < m0 - 100 and b0["exit"] == 1 and b200["exit"] in (1, 3)
            and b200["late"] < b0["late"]):
        raise SystemExit(f"Timing audit changed: {m0:.0f} us at 0, {m200:.0f} us at 200")
    result = yoin.compare(runs["reply-after-work"], runs["reply-first"])
    if not result["regression"] or yoin.compare(runs["reply-after-work"], runs["worker"])["regression"]:
        raise SystemExit("compare no longer separates the regression from the fix")
    (out / "compare.md").write_text(yoin.compare_text(result, runs["reply-after-work"], True) + "\n")
    print(f"Expected pattern holds. Borderline probe median {m0:.0f} us at 0 us delay, "
          f"{m200:.0f} us at 200 us.")


def gate(before, after, args):
    build_image()
    out = new_out()
    with Session(out / "serial.log") as s:
        r = Run(s, out)
        for name, command in (("before", before), ("after", after)):
            r.sh(f"{command} & sleep 0.3")
            r.yoin(name, " ".join(shlex.quote(a) for a in args))
            r.sh(f"slay -f {shlex.quote(command.split()[0])}", quiet=True)
        r.save_console()
    b, a = yoin.load(out / "before.json"), yoin.load(out / "after.json")
    result = yoin.compare(b, a)
    print(yoin.compare_text(result, b))
    (out / "compare.md").write_text(yoin.compare_text(result, b, True) + "\n")
    return 1 if result["regression"] else 0


def main():
    argv = sys.argv[1:]
    yoin_args = argv[argv.index("--") + 1:] if "--" in argv else []
    argv = argv[:argv.index("--")] if "--" in argv else argv
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["demo", "test", "gate"])
    ap.add_argument("--before", help="guest command that starts the current service")
    ap.add_argument("--after", help="guest command that starts the changed service")
    a = ap.parse_args(argv)
    if a.mode == "gate":
        if not (a.before and a.after and yoin_args):
            ap.error("gate needs --before CMD --after CMD -- YOIN-ARGS")
        return gate(a.before, a.after, yoin_args)
    demo(test=a.mode == "test")
    return 0


if __name__ == "__main__":
    sys.exit(main())
