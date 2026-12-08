"""SpaceZ experiment layouts and input sizes in KiB."""

import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

BUILD_FORMAT = "spacez-benchmark-build-v2"
CASES = {
    "01-cloudflare-dict": ("(2,3)", 1),
    "02-rocksdb": ("(3,2)", 8),
    "03-zfs": ("(3,1)", 8),
    "04-zram": ("(4,1)", 4),
    "05-baseline": ("(1,1)", 4),
    "06-epoch": ("(1,1)", 4),
    "07-two-byte": ("(1,1)", 4),
    "08-zfs-l1": ("(4,1)", 8),
}


def checksum(path):
    sha = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            sha.update(block)
    return sha.hexdigest()


def artifact_hashes(folder, dictionary):
    files = ["zstd_comp.xclbin", "zstd_compress", "hierarchy_routed.rpt", "xclbin_info.txt"]
    if dictionary:
        files.append("kernel_dict_builder")
    result = {}
    for name in files:
        path = folder / name
        if not path.is_file() or not path.stat().st_size:
            raise ValueError(f"{path}: missing or empty build artifact")
        result[name] = checksum(path)
    return result


def verify_archive(folder, case):
    complete = folder / "complete"
    if not complete.is_file():
        raise ValueError(f"{folder}: missing completed build; run experiments/build.py first")
    manifest = folder / "build.json"
    record = json.loads(manifest.read_text())
    if record.get("command") != case.command:
        raise ValueError(f"{manifest}: command differs from the benchmark configuration for {case.name}")
    if record.get("format") != BUILD_FORMAT:
        raise ValueError(f"{manifest}: unsupported benchmark build format")
    if complete.read_text().strip() != checksum(manifest):
        raise ValueError(f"{manifest}: completion checksum mismatch")
    hashes = artifact_hashes(folder, case.dictionary)
    if record.get("artifacts_sha256") != hashes:
        raise ValueError(f"{folder}: artifact SHA-256 mismatch; check the original build")
    return hashes
