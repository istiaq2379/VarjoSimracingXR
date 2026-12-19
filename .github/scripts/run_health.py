#!/usr/bin/env python3
"""Writes the CI run log: the layer check and the CTest output, the unit test
results per UT ID, then the run health summary (plan: Proof of a working change).

CI runs no game and no headset, so every rig indicator is n/a. The extra lines
before result= say what CI did check: the bench, layer and launcher builds and
the unit tests. result=PASS only when all of those pass.

Usage: run_health.py <results dir> <run log path>
The results dir holds the downloaded artifacts (layer-check.txt, junit-*.xml,
ctest-*.txt, toolchain.txt, in any subfolder). Environment: BENCH_RESULT, LAYER_RESULT,
LAUNCHER_RESULT, UNIT_RESULT (the jobs' results), RUN_COMMIT, RUN_BRANCH, RUN_URL.
Prints a Markdown summary for the GitHub job summary.
"""
import datetime
import os
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

CONFIGS = ("Debug", "Release")


def find(root: Path, name: str):
    hits = sorted(root.rglob(name))
    return hits[0] if hits else None


def read(path):
    return path.read_text(encoding="utf-8-sig", errors="replace").rstrip() if path else None


def junit(path):
    """Counts per outcome, and per UT ID, from a CTest JUnit file."""
    totals = {"passed": 0, "failed": 0, "skipped": 0}
    per_id = {}
    for case in ET.parse(path).getroot().iter("testcase"):
        status = case.get("status", "")
        if case.find("failure") is not None or case.find("error") is not None or status == "fail":
            outcome = "failed"
        elif case.find("skipped") is not None or status in ("notrun", "disabled"):
            outcome = "skipped"
        else:
            outcome = "passed"
        totals[outcome] += 1
        match = re.search(r"(?:^|[._/])UT(\d{2})_", case.get("name", ""))
        test_id = f"UT-{match.group(1)}" if match else "no ID"
        per_id.setdefault(test_id, {"passed": 0, "failed": 0, "skipped": 0})[outcome] += 1
    return totals, per_id


def counts(c):
    return f"passed={c['passed']} failed={c['failed']} skipped={c['skipped']}"


def main():
    results, log_path = Path(sys.argv[1]), Path(sys.argv[2])
    env = os.environ.get
    commit = env("RUN_COMMIT", "unknown")[:7]
    branch = env("RUN_BRANCH", "unknown")
    run_url = env("RUN_URL", "")
    date = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    job = {name: env(f"{name.upper()}_RESULT", "unknown") for name in ("bench", "layer", "launcher", "unit")}

    toolchain = read(find(results, "toolchain.txt")) or "image=n/a vs=n/a msvc=n/a cmake=n/a"
    toolchain = " ".join(toolchain.split())
    body = [f"SimRacingXR CI run log: {run_url}", f"commit={commit} branch={branch}",
            f"toolchain: {toolchain}", ""]

    layer_check = read(find(results, "layer-check.txt"))
    body += ["--- API layer check (Windows x64, MSVC) ---",
             layer_check or "(no layer check: the layer job stopped before it)", ""]
    layer_ok = job["layer"] == "success" and bool(layer_check) and "layer_check=PASS" in layer_check

    unit_lines, unit_ok, per_config = [], job["unit"] == "success", {}
    for config in CONFIGS:
        body += [f"--- Unit tests, {config} (ctest) ---",
                 read(find(results, f"ctest-{config}.txt")) or "(no ctest output)", ""]
        junit_file = find(results, f"junit-{config}.xml")
        if junit_file is None:
            unit_ok = False
            unit_lines.append(f"unit_tests_{config.lower()}=n/a FAIL")
            continue
        totals, per_id = junit(junit_file)
        per_config[config] = per_id
        ok = totals["failed"] == 0 and totals["passed"] > 0
        unit_ok = unit_ok and ok
        unit_lines.append(f"unit_tests_{config.lower()}={counts(totals)} {'PASS' if ok else 'FAIL'}")

    ids = sorted({i for per_id in per_config.values() for i in per_id})
    body.append("--- Unit tests per ID ---")
    for test_id in ids:
        parts = [f"{config} {counts(per_config[config].get(test_id, {'passed': 0, 'failed': 0, 'skipped': 0}))}"
                 for config in CONFIGS if config in per_config]
        body.append(f"{test_id}: " + "; ".join(parts))
    if not ids:
        body.append("(no JUnit results)")
    body.append("")

    bench_ok = job["bench"] == "success"
    launcher_ok = job["launcher"] == "success"
    result = "PASS" if bench_ok and layer_ok and launcher_ok and unit_ok else "FAIL"
    summary = [
        "=== SimRacingXR run health ===",
        f"commit={commit} branch={branch} date={date}",
        f"target=ci-windows-x64 {toolchain} varjo_base=n/a duration_s=n/a warmup_s=n/a",
        "layer_loaded=n/a state=n/a",
        "errors=n/a passthrough_fallbacks=n/a crash=n/a clean_shutdown=n/a",
        "hook_cpu_ms_p99=n/a budget=0.30 n/a",
        "mask_gpu_ms_p99=n/a budget=0.50 n/a",
        "missed_frames=n/a baseline=n/a n/a",
        "cpu_private_growth_mb_per_h=n/a budget=2 n/a",
        "gpu_dedicated_growth_mb=n/a budget=0 n/a",
        "csv_rows=n/a expected=n/a gaps=n/a n/a",
        "openxr_validation_errors=n/a",
        f"bench_build=Release,Debug {'PASS' if bench_ok else 'FAIL'}",
        f"layer_build=Release,Debug {'PASS' if layer_ok else 'FAIL'}",
        f"launcher_build=Release {'PASS' if launcher_ok else 'FAIL'}",
        *unit_lines,
        f"result={result}",
    ]
    log_path.write_text("\n".join(body + summary) + "\n", encoding="utf-8")

    md = ["## Run health", "",
          "| Job | Result |", "| --- | --- |",
          *[f"| {name} | {result_} |" for name, result_ in job.items()], ""]
    if ids:
        md += ["| Test ID | " + " | ".join(c for c in CONFIGS if c in per_config) + " |",
               "| --- |" + " --- |" * len(per_config)]
        for test_id in ids:
            md.append(f"| {test_id} | " + " | ".join(
                counts(per_config[c].get(test_id, {"passed": 0, "failed": 0, "skipped": 0}))
                for c in CONFIGS if c in per_config) + " |")
        md.append("")
    md += ["```text", *summary, "```"]
    print("\n".join(md))


if __name__ == "__main__":
    main()
