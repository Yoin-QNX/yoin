"""Build the offline report from fresh checks of the pinned catalogs."""
import json
from pathlib import Path

from signalfit import check

PROFILES = [
    ("VSS 3.0", "vss3", "left"),
    ("QNX QPP", "qpp", "left"),
    ("QNX QPP", "qpp", "right"),
    ("VSS 4.0", "vss4", "left"),
    ("VSS 6.1", "vss6", "right"),
]


def compare():
    runs = []
    for label, source, side in PROFILES:
        variants = {}
        for name in ("original", "qpp"):
            result = check(Path(f"readers/{name}.csv"), Path(f"catalogs/{source}.json"),
                           side, Path("readers/dashboard.json"))
            variants[name] = result
            status = "PASS" if result["passed"] else "FAIL"
            print(f"{label:10}  {side:6}  {name:9}  {status:5}  mismatches {result['failures']}")
        runs.append(dict(label=label, side=side, variants=variants))
    return runs


if __name__ == "__main__":
    runs = compare()
    out = Path("build")
    out.mkdir(exist_ok=True)
    payload = json.dumps(runs, indent=2)
    (out / "report.json").write_text(payload + "\n", encoding="utf-8")
    page = Path("src/report.html").read_text(encoding="utf-8")
    (out / "report.html").write_text(page.replace("/*RESULTS*/", payload.replace("<", "\\u003c")),
                                     encoding="utf-8")
    print("Open build/report.html or inspect build/report.json")
