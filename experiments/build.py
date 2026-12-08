#!/usr/bin/env python3
"""Build the eight SpaceZ benchmark configurations."""

import argparse
import fcntl
import hashlib
import json
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

from benchmark_cases import BUILD_FORMAT, CASES, ROOT, artifact_hashes, checksum, verify_archive

sys.path.insert(0, str(ROOT / "tools"))
from ensure_zstd import ensure_zstd
from models import design_selector, resource_model

SHELL_PLATFORM = "xilinx_u55c_gen3x16_xdma_3_202210_1"
HIERARCHY_TCL = ROOT / "experiments" / "hierarchy.tcl"
VPP_FLAGS = ("--save-temps --vivado.synth.jobs 2 --vivado.impl.jobs 1 "
             "--vivado.param general.maxThreads=4")


def profile(name, mode, *, window, block, short, long, dict_capacity, max_file):
    return design_selector.Application(name, name, "Benchmarks", mode, {
        "WINDOW_LOG": window, "BLOCK_LOG": block,
        "CHAIN_LOG": short, "HASH_TABLE_LOG": long,
        "SRC_SHORT_HASH_LOG": short, "SRC_LONG_HASH_LOG": long,
        "DICT_CAPACITY_LOG": dict_capacity, "MAX_FILE_LOG": max_file,
    })


@dataclass
class Build:
    name: str
    command: list
    width: int
    dictionary: bool


def build_case(name, application, config, width=2, epoch=True):
    layout, _ = CASES[name]
    dictionary = application.mode == "dictionary"
    command = design_selector.hardware_build_command(
        SHELL_PLATFORM, application.mode, layout, config,
        targets=("kernel_dict_builder", "all") if dictionary else ("all",),
        extra_defines=() if epoch else ("-DZSTD_CFG_EPOCH_MAX=1",),
    )
    command.insert(1, "-j1")
    command.extend([f"LZ77_BYTES={width}", "LZ77_HASH_BANKS=2", "KERNEL_FREQ=300",
                    f"VPP_FLAGS={VPP_FLAGS}", "HOST_ZSTD_ROOT=third_party/zstd"])
    return Build(name, command, width, dictionary)


def benchmark_builds():
    cloudflare = profile("Cloudflare", "dictionary", window=17, block=10, short=15, long=0,
                         dict_capacity=16, max_file=17)
    rocksdb = profile("RocksDB", "plain", window=13, block=13, short=14, long=14,
                      dict_capacity=12, max_file=13)
    zfs = profile("ZFS", "plain", window=13, block=13, short=13, long=13,
                  dict_capacity=13, max_file=13)
    zram = profile("zram", "plain", window=12, block=12, short=14, long=14,
                   dict_capacity=12, max_file=12)
    zfs_l1 = profile("ZFS L1", "plain", window=13, block=13, short=13, long=0,
                     dict_capacity=13, max_file=13)
    builds = []
    for name, application, platform in (
        ("01-cloudflare-dict", cloudflare, "u55c"),
        ("02-rocksdb", rocksdb, "smartssd"),
        ("03-zfs", zfs, "ku15p"),
        ("04-zram", zram, "versal-edge"),
    ):
        expected, input_kib = CASES[name]
        result = design_selector.recommend(
            application=application, platform=resource_model.PLATFORMS[platform],
            input_bytes=input_kib * 1024,
            target_frequency_mhz=300, budget_fraction=0.25,
        )
        layout = result.selected.estimate.lz_sets
        if layout != expected:
            raise ValueError(f"{name}: DSE selected {layout}, benchmark requires {expected}. "
                             "Check the platform profiles and model before building.")
        builds.append(build_case(name, application, result.config))
    config = design_selector.application_config(zram)
    builds.extend([
        build_case("05-baseline", zram, config, width=1, epoch=False),
        build_case("06-epoch", zram, config, width=1),
        build_case("07-two-byte", zram, config),
        build_case("08-zfs-l1", zfs_l1, design_selector.application_config(zfs_l1)),
    ])
    return builds


def project_files():
    ensure_zstd()
    files = [Path(p) for p in ("Makefile", "makefile_us_alveo.mk", "utils.mk",
                               "tools/gen_kernel.py", "tools/models/lz_layout.py",
                               "tools/kernel_dict_builder.cpp", "tools/ensure_zstd.py",
                               "experiments/host/benchmark_host.cpp", "experiments/host/host_bandwidth.hpp")]
    for directory in ("common", "src", "third_party/zstd/lib"):
        for path in (ROOT / directory).rglob("*"):
            rel = path.relative_to(ROOT)
            if (path.is_file() and not any(s.startswith(".") or s == "obj" for s in rel.parts)
                    and path.suffix not in (".a", ".o", ".d")
                    and rel != Path("src/host/host.cpp")
                    and not (rel.parent == Path("src") and path.name.startswith("gen_"))):
                files.append(rel)
    return sorted(files)


def source_digest(files):
    digest = hashlib.sha256()
    for rel in files:
        data = (ROOT / rel).read_bytes()
        fingerprint = hashlib.sha256(data).digest()
        digest.update(rel.as_posix().encode() + b"\0")
        digest.update(fingerprint)
    return digest.hexdigest()


def kernel_files(files):
    return [path for path in files
            if (path.parts[0] == "src" and path.parts[:2] != ("src", "host"))
            or str(path) in ("tools/gen_kernel.py", "tools/models/lz_layout.py",
                             "Makefile", "makefile_us_alveo.mk", "utils.mk")]


def prepare_work(work, files):
    if work.exists():
        return
    with tempfile.TemporaryDirectory(dir=work.parent) as tmp:
        staged = Path(tmp) / "source"
        for rel in files:
            dest = staged / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(ROOT / rel, dest)
        makefile = staged / "Makefile"
        makefile.write_text("HOST_MAIN := experiments/host/benchmark_host.cpp\n"
                            "HOST_HDRS += experiments/host/host_bandwidth.hpp\n"
                            ".DELETE_ON_ERROR:\n" + makefile.read_text())
        staged.rename(work)


def single_file(work, pattern):
    matches = list(work.glob(pattern))
    if len(matches) != 1 or not matches[0].is_file() or not matches[0].stat().st_size:
        raise RuntimeError(f"Expected one nonempty {pattern} in {work}, found {matches}")
    return matches[0]


def build_manifest(case, digest, kernel_digest):
    return {"format": BUILD_FORMAT, "command": case.command, "sources_sha256": digest,
            "kernel_sources_sha256": kernel_digest}


def compatible_kernel(record, manifest):
    return (record.get("format") == BUILD_FORMAT
            and record.get("command") == manifest["command"]
            and record.get("kernel_sources_sha256") == manifest["kernel_sources_sha256"])


def host_command(case):
    return ["make", "-j1", "host", *(arg for arg in case.command if "=" in arg)]


def xclbin_uuid(info):
    match = re.search(r"^\s*UUID \(xclbin\):\s*([0-9a-fA-F-]+)\s*$", info, re.MULTILINE)
    if not match:
        raise ValueError("Missing xclbin UUID in xclbinutil report")
    return match.group(1).lower()


def refresh_host(case, folder, files, manifest):
    hashes = verify_archive(folder, case)
    if not compatible_kernel(json.loads((folder / "build.json").read_text()), manifest):
        raise RuntimeError(f"{folder}: archived configuration or kernel sources differ")
    xclbin = single_file(folder, "zstd_comp.xclbin")
    uuid = xclbin_uuid((folder / "xclbin_info.txt").read_text())
    info = subprocess.check_output(["xclbinutil", "--info", "--input", str(xclbin)], text=True)
    if xclbin_uuid(info) != uuid:
        raise RuntimeError(f"{xclbin}: UUID differs from the archived build report")
    record = {**manifest, "host_command": host_command(case), "xclbin_uuid": uuid,
              "xclbin_sha256": hashes[xclbin.name]}
    binary = folder / "benchmark_host"
    metadata = folder / "benchmark_host.json"
    if binary.is_file() and metadata.is_file():
        previous = json.loads(metadata.read_text())
        old_host_sha256 = previous.pop("host_sha256", None)
        if previous == record and old_host_sha256 == checksum(binary):
            print("  measurement host is current", flush=True)
            return
    with tempfile.TemporaryDirectory(dir=folder) as tmp:
        work = Path(tmp) / "source"
        prepare_work(work, files)
        log_path = folder / "benchmark_host.log"
        print(f"  log: {log_path}", flush=True)
        with log_path.open("w") as log:
            print("$", shlex.join(record["host_command"]), file=log, flush=True)
            subprocess.run(record["host_command"], cwd=work, stdout=log,
                           stderr=subprocess.STDOUT, check=True)
        built = single_file(work, "zstd_compress_*")
        version = subprocess.check_output([str(built), "--benchmark-host-version"], text=True).strip()
        if version != "spacez-benchmark-host-v1":
            raise RuntimeError(f"{folder}: unsupported measurement host {version!r}")
        record["host_sha256"] = checksum(built)
        ready = Path(tmp) / "benchmark_host.json"
        ready.write_text(json.dumps(record, indent=2) + "\n")
        built.replace(binary)
        ready.replace(metadata)


def run_case(case, folder, files, manifest):
    folder.mkdir(exist_ok=True)
    work = folder / "work"
    recorded = folder / "build.json"
    if recorded.exists():
        if not compatible_kernel(json.loads(recorded.read_text()), manifest):
            raise RuntimeError(f"{folder}: source or configuration changed; use a fresh --output directory.")
    elif any(folder.iterdir()):
        raise RuntimeError(f"Refusing to reuse unrecognized build directory {folder}")
    else:
        temp = folder / "build.json.tmp"
        temp.write_text(json.dumps(manifest, indent=2) + "\n")
        temp.replace(recorded)

    binaries = {"zstd_comp.xclbin": "build_dir.hw.*/zstd_comp.xclbin",
                "zstd_compress": "zstd_compress_*"}
    if case.dictionary:
        binaries["kernel_dict_builder"] = "tools/kernel_dict_builder"
    done = folder / "complete"
    if done.exists():
        verify_archive(folder, case)
        if work.exists():
            shutil.rmtree(work)
        print("  already built", flush=True)
        return

    prepare_work(work, files)
    log_path = folder / "build.log"
    print(f"  log: {log_path}", flush=True)
    with log_path.open("a") as log:
        print("$", shlex.join(case.command), file=log, flush=True)
        subprocess.run(case.command, cwd=work, stdout=log, stderr=subprocess.STDOUT, check=True)
        dcp = single_file(work, "_x.hw.*/link/vivado/vpl/prj/prj.runs/impl_1/*_routed.dcp")
        subprocess.run(["vivado", "-mode", "batch", "-source", str(HIERARCHY_TCL), "-tclargs",
                        str(dcp), str(folder / "hierarchy_routed.rpt")], cwd=work,
                       stdout=log, stderr=subprocess.STDOUT, check=True)
        single_file(folder, "hierarchy_routed.rpt")
        for name, pattern in binaries.items():
            shutil.copy2(single_file(work, pattern), folder / name)
        with (folder / "xclbin_info.txt").open("w") as info:
            subprocess.run(["xclbinutil", "--info", "--input", str(folder / "zstd_comp.xclbin")],
                           stdout=info, stderr=log, check=True)
        single_file(folder, "xclbin_info.txt")
        for report in work.glob("_x.hw.*/reports/link/imp/*_timing_summary_routed.rpt"):
            shutil.copy2(report, folder / report.name)
    record = json.loads(recorded.read_text())
    record["artifacts_sha256"] = artifact_hashes(folder, case.dictionary)
    temp = folder / "build.json.tmp"
    temp.write_text(json.dumps(record, indent=2) + "\n")
    temp.replace(recorded)
    marker = folder / "complete.tmp"
    marker.write_text(checksum(recorded) + "\n")
    marker.replace(done)
    shutil.rmtree(work)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dry-run", action="store_true", help="show all commands without building")
    parser.add_argument("--hosts-only", action="store_true",
                        help="build measurement hosts alongside eight existing xclbins")
    parser.add_argument("--output", type=Path, default=ROOT / "benchmark-builds",
                        help="directory for build artifacts and the current Vitis work tree")
    parser.add_argument("--measure", type=Path, metavar="CORPUS_DIR",
                        help="measure all eight builds after the queue succeeds")
    args = parser.parse_args()
    if args.measure is not None:
        if args.dry_run or args.hosts_only:
            parser.error("--measure requires a hardware build")
        import measure
        corpus = args.measure.expanduser().resolve()
        measure.check_inputs(corpus, measure.default_output())
    builds = benchmark_builds()
    if args.dry_run:
        for case in builds:
            command = host_command(case) if args.hosts_only else case.command
            print(f"{case.name}\n  {shlex.join(command)}")
        return
    output = args.output.resolve()
    if output == ROOT or any(ROOT / p == output or ROOT / p in output.parents
                             for p in ("src", "tools", "common", "third_party", "experiments")):
        parser.error("choose an output directory outside the source inputs")
    output.mkdir(parents=True, exist_ok=True)
    with (output / ".lock").open("a") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            parser.error(f"another build is using {output}")
        files = project_files()
        digest = source_digest(files)
        kernel_digest = source_digest(kernel_files(files))
        for index, case in enumerate(builds, 1):
            print(f"[{index}/{len(builds)}] {case.name}", flush=True)
            manifest = build_manifest(case, digest, kernel_digest)
            folder = output / case.name
            if args.hosts_only:
                refresh_host(case, folder, files, manifest)
            else:
                run_case(case, folder, files, manifest)
    what = "measurement hosts" if args.hosts_only else "builds"
    print(f"All {len(builds)} {what} are ready in {output}", flush=True)
    if args.measure is not None:
        measure.run(output, corpus, measure.default_output())


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, RuntimeError, subprocess.CalledProcessError) as exc:
        sys.exit(f"Experiment stopped: {exc}")
