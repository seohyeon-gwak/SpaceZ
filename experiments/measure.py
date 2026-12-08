#!/usr/bin/env python3
"""Measure the eight SpaceZ builds and write benchmark results."""

import argparse
import fcntl
import json
import os
import re
import subprocess
import sys
from datetime import datetime, timezone
from functools import lru_cache
from pathlib import Path

from corpus import SIZES, inputs, prepare
from measurement import measure_case, measurement_host
from benchmark_cases import CASES, ROOT, verify_archive
from benchmark_tables import read_build_facts, render_tables

FORMAT = "spacez-benchmark-measurements-v1"


@lru_cache(maxsize=1)
def expected_builds():
    from build import benchmark_builds
    return {case.name: case for case in benchmark_builds()}


def validate_build(name, folder):
    hashes = verify_archive(folder, expected_builds()[name])
    measurement_host(folder)
    return {**read_build_facts(folder), "artifacts_sha256": hashes, "archive_verified": True}


def ensure_board_idle():
    target = os.environ.get("ZSTD_DEVICE_NAME", "xilinx_u55c_gen3x16_xdma_base_3")
    if not target.strip():
        raise ValueError("ZSTD_DEVICE_NAME must identify the measurement FPGA")
    pci = Path("/sys/bus/pci")
    devices = {path.parent for path in (pci / "devices").glob("*/kdsstat")}
    devices.update(pci / "devices" / dev.name for dev in (pci / "drivers/xocl").glob("*:*:*.*"))
    matched = False
    for device in sorted(devices):
        vbnv = next(device.glob("rom.*/VBNV"), None)
        name = vbnv.read_text().strip() if vbnv else ""
        if not name:
            raise RuntimeError(f"{device}: cannot identify FPGA (missing VBNV); check XRT")
        if target not in name:
            continue
        matched = True
        path = device / "kdsstat"
        text = path.read_text()
        for field in ("outstanding execs", "contexts"):
            values = re.findall(rf"^[ \t]*{field}:[ \t]*(.*)$", text, re.MULTILINE)
            if len(values) != 1 or not values[0].strip().isdecimal():
                raise RuntimeError(f"{path}: cannot verify FPGA state ({field}); check XRT")
            if int(values[0]):
                raise RuntimeError(f"{path}: FPGA occupied ({field}); retry when the board is idle")
    if not matched:
        raise RuntimeError(f"Cannot verify an idle FPGA matching {target!r}; check XRT and ZSTD_DEVICE_NAME")


def save_json(path, data):
    temp = path.with_suffix(".json.tmp")
    temp.write_text(json.dumps(data, indent=2, allow_nan=False) + "\n")
    temp.replace(path)


def write_report(path):
    record = json.loads(path.read_text())
    if record.get("format") != FORMAT:
        raise ValueError(f"{path}: unrecognized results format")
    results = record["cases"]
    missing = [name for name in CASES if name not in results]
    if missing:
        raise ValueError(f"{path}: missing results for {', '.join(missing)}")
    for name in CASES:
        result = results[name]
        runs = result["runs"]
        if (result["verified"] is not True or len(runs) != 1 or result["warmups"] != 0
                or runs[0]["verified"] is not True):
            raise ValueError(f"{name}: expected one verified run without warmup")
    tables = render_tables(results)
    output = path.with_name("tables.md")
    output.write_text(tables)
    print(tables)
    print(f"Saved {output}", flush=True)


def check_inputs(corpus, output):
    raw = inputs(corpus)
    input_dirs = [raw] if raw else [corpus / f"silesia_{kib}" for kib in SIZES] + [corpus / "silesia_1_dicts"]
    if any(directory == output or directory in output.parents for directory in input_dirs):
        raise ValueError("Choose a results directory outside the measurement inputs")
    if output.exists():
        raise ValueError(f"{output} already exists. Choose a new --output or use --report for existing data.")
    return raw


def default_output():
    return ROOT / "benchmark-results" / datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")


def run(builds, corpus, output):
    raw = check_inputs(corpus, output)
    folders = {name: builds / name for name in CASES}
    facts = {name: validate_build(name, folder) for name, folder in folders.items()}
    if raw:
        corpus = prepare(raw)
    shared_lock = ROOT.parent / ".fpga-benchmark.lock"
    default_lock = shared_lock if shared_lock.is_file() else Path.home() / shared_lock.name
    lock_path = Path(os.environ.get("SPACEZ_FPGA_LOCK", default_lock)).expanduser()
    with lock_path.open("a") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as exc:
            raise RuntimeError(f"Another measurement holds {lock_path}") from exc
        ensure_board_idle()
        output.mkdir(parents=True)
        path = output / "results.json"
        print(f"Measurement results: {output}", flush=True)
        data = {"format": FORMAT, "builds": str(builds), "corpus": str(corpus), "cases": {}}
        if raw:
            data["source_corpus"] = str(raw)
        save_json(path, data)
        for index, name in enumerate(CASES, 1):
            ensure_board_idle()
            print(f"[{index}/{len(CASES)}] {name}", flush=True)
            result = measure_case(name, folders[name], corpus, output / name,
                                  expected_hashes=facts[name]["artifacts_sha256"])
            if not result["verified"]:
                raise ValueError(f"{name}: verification failed")
            data["cases"][name] = {**facts[name], **result}
            save_json(path, data)
    write_report(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--builds", type=Path, help="build.py output directory (default: benchmark-builds)")
    parser.add_argument("--corpus", type=Path, help="original Silesia directory or prepared corpus root (default: CORPUS_DIR)")
    parser.add_argument("--output", type=Path, help="new session directory (default: benchmark-results/UTC timestamp)")
    parser.add_argument("--report", type=Path, metavar="RESULTS.JSON", help="regenerate tables from an existing run")
    args = parser.parse_args()
    if args.report:
        if args.corpus or args.output or args.builds:
            parser.error("--report reads only the specified results.json")
        write_report(args.report.resolve())
        return
    corpus = args.corpus or os.environ.get("CORPUS_DIR")
    if not corpus:
        parser.error("supply --corpus or set CORPUS_DIR")
    builds = args.builds or ROOT / "benchmark-builds"
    output = args.output or default_output()
    run(builds.resolve(), Path(corpus).expanduser().resolve(), output.resolve())


if __name__ == "__main__":
    try:
        main()
    except (KeyError, TypeError, ValueError, OSError, RuntimeError, subprocess.CalledProcessError) as error:
        sys.exit(f"Measurement stopped: {error}")
