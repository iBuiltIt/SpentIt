#!/usr/bin/env python3
"""Run the app Release CTest inventory and record which cases finished."""
import argparse
import collections
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import xml.etree.ElementTree as ET


def test_runs(args, base, ctest, tests):
    """Use separate worker counts without relying on a fixed list of core tests."""
    if args.jobs is not None or args.label:
        return [("selected", args.jobs or (6 if args.label == "durability" else 4), ctest)]
    durability = sum(any(p["name"] == "LABELS" and "durability" in p["value"]
                         for p in test.get("properties", [])) for test in tests)
    if not durability or durability == len(tests):
        return [("selected", 6 if durability else 4, ctest)]
    # CTest accepts one exclusion regex. Keep the native exclusion in both runs.
    exclude = "^(durability|native)$" if args.exclude_native else "^durability$"
    return [("other", 4, [*base, "-LE", exclude]),
            ("durability", 6, [*ctest, "-L", "^durability$"])]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build/import-ui-rules-release"))
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--jobs", type=int, help="Override the default 6 durability and 4 other workers")
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument("--label", choices=("core", "durability", "native"))
    selection.add_argument("--exclude-native", action="store_true",
                           help="Run the complete offscreen and storage suite without a desktop session")
    parser.add_argument("--verbose", action="store_true", help="Stream individual test progress")
    parser.add_argument("--exhaustive", action="store_true",
                        help="Inject at every write and sync in the journal sweeps")
    args = parser.parse_args()
    if args.jobs is not None and args.jobs < 1:
        parser.error("--jobs requires a positive number")

    args.output.mkdir(parents=True, exist_ok=False)
    base = ["ctest", "--test-dir", str(args.build.resolve())]
    ctest = base.copy()
    if args.label:
        ctest += ["-L", f"^{args.label}$"]
    if args.exclude_native:
        ctest += ["-LE", "^native$"]
    inventory = subprocess.check_output([*ctest, "--show-only=json-v1"], text=True)
    (args.output / "inventory.json").write_text(inventory, encoding="utf-8")
    tests = json.loads(inventory)["tests"]
    planned = [test["name"] for test in tests]
    if not planned:
        parser.error("CTest selected no tests")

    runs = test_runs(args, base, ctest, tests)
    env = dict(os.environ, ISPENTIT_EXHAUSTIVE="1" if args.exhaustive else "0")
    combined = ET.Element("testsuites")
    phases = []
    started = time.monotonic()
    status = None
    try:
        for name, jobs, command in runs:
            directory = args.output if len(runs) == 1 else args.output / name
            directory.mkdir(exist_ok=True)
            junit = (directory / "results.xml").resolve()
            log = (directory / "ctest.log").resolve()
            before = time.monotonic()
            code = subprocess.call([
                *command, "-j", str(jobs), "--output-on-failure",
                "--output-log", str(log), "--output-junit", str(junit),
                *(["--verbose"] if args.verbose else []),
            ], env=env)
            phases.append({"name": name, "jobs": jobs, "ctest_exit": code,
                           "elapsed_seconds": round(time.monotonic() - before, 2)})
            status = status or code
            try:
                combined.append(ET.parse(junit).getroot())
            except (ET.ParseError, FileNotFoundError):
                status = status or 1
            if len(runs) > 1 and log.exists():
                with log.open("rb") as src, (args.output / "ctest.log").open("ab") as dst:
                    shutil.copyfileobj(src, dst)
    finally:
        if len(runs) > 1:
            ET.ElementTree(combined).write(args.output / "results.xml", encoding="utf-8", xml_declaration=True)
        cases = list(combined.iter("testcase"))
        results = {}
        for case in cases:
            if case.find("failure") is not None or case.find("error") is not None:
                result = "failed"
            elif case.find("skipped") is not None or case.get("status") == "notrun":
                result = "skipped"
            else:
                result = "passed"
            results[case.attrib["name"]] = result

        complete = collections.Counter(planned) == collections.Counter(
            case.attrib["name"] for case in cases
        ) and "skipped" not in results.values()
        passed = complete and status == 0 and all(result == "passed" for result in results.values())
        (args.output / "manifest.json").write_text(json.dumps({
            "complete": complete,
            "passed": passed,
            "ctest_exit": status,
            "elapsed_seconds": round(time.monotonic() - started, 2),
            "jobs": runs[0][1] if len(runs) == 1 else None,
            "phases": phases,
            "label": args.label,
            "exclude_native": args.exclude_native,
            "exhaustive": args.exhaustive,
            "planned": planned,
            "results": results,
            "missing": sorted(set(planned) - results.keys()),
        }, indent=2) + "\n", encoding="utf-8")
        print(f"Run manifest: {args.output / 'manifest.json'}", flush=True)
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
