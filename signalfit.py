#!/usr/bin/env python3
"""Check declared QPP binary reads against a catalog or captured metadata."""

import argparse
import csv
import hashlib
import json
import re
import sys
from pathlib import Path

# Fixed-width scalar QPP values. Array and string reads need a different client.
SCALARS = {"boolean": ("bool", 1), "float": ("float", 4), "double": ("double", 8)}
for prefix in ("int", "uint"):
    for bits in (8, 16, 32, 64):
        SCALARS[f"{prefix}{bits}"] = (f"{prefix}{bits}_t", bits // 8)


def unique(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON field {key!r}")
        result[key] = value
    return result


def load_json(data):
    # The QPP reference catalog starts with a C-style attribution block.
    text = re.sub(r"^\s*/\*.*?\*/", "", data.decode("utf-8-sig"), count=1, flags=re.S)
    obj = json.loads(text, object_pairs_hook=unique)
    if not isinstance(obj, dict) or not obj:
        raise ValueError("expected a nonempty JSON object")
    return obj


def flatten(tree, prefix=""):
    if not isinstance(tree, dict) or not tree:
        raise ValueError(f"invalid branch {prefix}")
    for name, node in tree.items():
        path = prefix + name
        if not name or "/" in name or not isinstance(node, dict):
            raise ValueError(f"invalid node {path}")
        if "children" in node:
            yield from flatten(node["children"], path + "/")
        else:
            yield path, node


def catalog(data):
    obj = load_json(data)
    if obj.get("format") == "qpp-metadata-v1":
        signals = obj.get("signals")
        if not isinstance(signals, dict) or not signals:
            raise ValueError("empty metadata capture")
        kind = "capture"
    else:
        signals = dict(flatten(obj))
        kind = "catalog"
    for path, item in signals.items():
        if (not isinstance(item, dict) or not isinstance(item.get("datatype"), str)
                or not item["datatype"] or not isinstance(item.get("unit", ""), str)):
            raise ValueError(f"invalid metadata for {path}")
    return kind, signals


def valid_path(path):
    # Restrict paths inserted into C string literals and QPP open() calls.
    return isinstance(path, str) and all(
        part == "{driver}" or re.fullmatch(r"[A-Za-z0-9_-]+", part)
        for part in path.split("/"))


def read_bindings(reader):
    names = set()
    with reader.open(newline="", encoding="utf-8-sig") as f:
        rows = csv.DictReader(f, strict=True)
        if rows.fieldnames != ["name", "path", "datatype", "unit"]:
            raise ValueError(f"{reader}: expected name,path,datatype,unit")
        for row in rows:
            if None in row or None in row.values():
                raise ValueError(f"{reader}:{rows.line_num}: expected four columns")
            name = row["name"]
            if (not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", name) or name in names
                    or not valid_path(row["path"]) or row["datatype"] not in SCALARS):
                raise ValueError(f"{reader}:{rows.line_num}: invalid or duplicate binding {row}")
            names.add(name)
            yield dict(row, line=rows.line_num)
    if not names:
        raise ValueError(f"{reader}: no bindings")


def describe_type(datatype):
    if datatype not in SCALARS:
        return datatype
    width = SCALARS[datatype][1]
    return f"{datatype} ({width} byte{'s' if width != 1 else ''})"


def check(reader, source, driver, intent=None):
    if driver not in ("left", "right", "unknown"):
        raise ValueError("invalid driver side")
    data = source.read_bytes()
    kind, signals = catalog(data)
    expected = load_json(intent.read_bytes()) if intent else {}
    if not all(valid_path(path) for path in expected.values()):
        raise ValueError("each requirement needs a signal path")
    rows = []
    for binding in read_bindings(reader):
        name = binding["name"]
        wanted = expected.pop(name, None)
        path = binding["path"]
        issues = []
        if "{driver}" in (path + (wanted or "")) and driver == "unknown":
            issues.append({"code": "LAYOUT", "message": "Specify the driver's side to resolve this read."})
        else:
            path = path.replace("{driver}", driver.title())
            if wanted:
                wanted = wanted.replace("{driver}", driver.title())
                if path != wanted:
                    issues.append({"code": "INTENT", "message": f"Expected {wanted} for {name}."})
        node = signals.get(path)
        if not node and "{driver}" not in path:
            issues.append({"code": "MISSING" if kind == "catalog" else "UNCHECKED",
                           "message": "No such catalog path." if kind == "catalog"
                           else "This path is absent from the capture."})
        if node:
            if node["datatype"] != binding["datatype"]:
                issues.append({"code": "TYPE", "message":
                               f"Reader expects {describe_type(binding['datatype'])}. "
                               f"Source declares {describe_type(node['datatype'])}."})
            if node.get("unit", "") != binding["unit"]:
                issues.append({"code": "UNIT", "message":
                               f"Reader expects {binding['unit'] or 'no unit'}, source declares {node.get('unit') or 'no unit'}."})
        rows.append(dict(binding, resolved=path, required=wanted,
                         actual={"datatype": node["datatype"], "unit": node.get("unit", "")}
                         if node else None, issues=issues))
    for name, path in expected.items():
        rows.append(dict(name=name, required=path, issues=[
            {"code": "OMITTED", "message": f"Required read is missing for {path}."}]))
    failures = sum(bool(row["issues"]) for row in rows)
    return dict(reader=str(reader), source=str(source), kind=kind, driver=driver,
                intent=str(intent) if intent else None, sha256=hashlib.sha256(data).hexdigest(),
                signals=len(signals), rows=rows, failures=failures, passed=failures == 0)


def summary(report):
    state = "PASS" if report["passed"] else "FAIL"
    lines = [f"{state}  {report['reader']}  |  {report['source']}  |  driver {report['driver']}"]
    if not report["intent"]:
        lines.append("  No intent file supplied. Checking each declared binding only.")
    for row in report["rows"]:
        key = f"{row.get('line', '-'):>3}  {row['name']}"
        lines.append(f"{key:24} {row.get('resolved', '')}")
        for issue in row["issues"]:
            lines.append(f"     {issue['code']}  {issue['message']}")
    lines.append(f"Reads needing attention  {report['failures']} of {len(report['rows'])}")
    return "\n".join(lines)


def header(report):
    if not report["passed"]:
        raise ValueError("refusing to generate unchecked bindings")
    lines = [f"/* Source SHA-256 {report['sha256']} */"]
    for row in report["rows"]:
        ctype, width = SCALARS[row["datatype"]]
        lines.append(f'READ_SIGNAL("{row["name"]}", "{row["resolved"]}", '
                     f'"{row["datatype"]}", {ctype}, {width})')
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reader", type=Path, help="CSV reader definition")
    parser.add_argument("source", type=Path, help="QPP catalog, expanded VSS JSON or metadata capture")
    parser.add_argument("--driver", choices=["left", "right", "unknown"], default="unknown")
    parser.add_argument("--intent", type=Path, help="required logical names and intended paths")
    parser.add_argument("--format", choices=["text", "json", "header"], default="text")
    args = parser.parse_args()
    try:
        report = check(args.reader, args.source, args.driver, args.intent)
        if args.format == "json":
            print(json.dumps(report, indent=2))
        elif args.format == "header":
            if report["passed"]:
                print(header(report), end="")
            else:
                print(summary(report), file=sys.stderr)
        else:
            print(summary(report))
        return 0 if report["passed"] else 1
    except (ValueError, OSError, csv.Error, RecursionError) as error:
        print(f"signalfit: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
