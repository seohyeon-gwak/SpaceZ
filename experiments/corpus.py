"""Prepare benchmark inputs from the twelve original Silesia files."""

import fcntl
import hashlib
import math
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from measurement import SILESIA
from benchmark_cases import CASES, ROOT, checksum

SIZES = sorted({kib for _, kib in CASES.values()})
CACHE = ROOT / "benchmark-results" / "corpora"
TRAINING = ["--train-fastcover=split=100,accel=1", "-3", "-vv", "-r"]


def inputs(directory):
    """Return the original directory, or None for an already prepared corpus."""
    if all((directory / f"silesia_{kib}").is_dir() for kib in SIZES) and all(
        (directory / "silesia_1" / name).is_dir()
        and (directory / "silesia_1_dicts" / f"{name}.dict").is_file()
        for name in SILESIA
    ):
        return None

    raw = directory if (directory / "dickens").is_file() else directory / "silesia"
    if not raw.is_dir():
        raw = directory
    missing = [name for name in SILESIA if not (raw / name).is_file()]
    if missing:
        raise ValueError(f"Select the original Silesia folder. Missing in {raw}: {', '.join(missing)}")
    for name, size in SILESIA.items():
        if (raw / name).stat().st_size != size:
            raise ValueError(f"{raw / name}: expected {size} bytes from the original Silesia corpus")
    if not shutil.which("zstd"):
        raise ValueError("Install the zstd CLI to train the Cloudflare dictionaries.")
    return raw


def split_file(source, folder, kib):
    name = source.name
    step = kib * 1024
    folder.mkdir(parents=True, exist_ok=True)
    with source.open("rb") as stream:
        for index, data in enumerate(iter(lambda: stream.read(step), b"")):
            path = folder / f"{name}{index:06d}"
            if path.is_file() and path.read_bytes() == data:
                continue
            path.write_bytes(data)


def valid_dictionary(path, dict_id):
    if not path.is_file() or not 8 < path.stat().st_size <= 65536:
        return False
    with path.open("rb") as stream:
        return stream.read(8) == b"\x37\xa4\x30\xec" + dict_id.to_bytes(4, "little")


def train(folder, destination, dict_id, size):
    if valid_dictionary(destination, dict_id):
        return
    print(f"Training {destination.name} from {math.ceil(size / 1024):,} samples", flush=True)
    with tempfile.TemporaryDirectory(dir=destination.parent) as tmp:
        trained = Path(tmp) / destination.name
        command = ["zstd", *TRAINING, str(folder), "--maxdict=65536",
                   f"--dictID={dict_id}", "-o", str(trained)]
        result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, errors="replace")
        if result.returncode:
            raise RuntimeError(f"Training {folder.name} failed: {result.stdout[-600:]}")
        counts = re.findall(r"(?:Loaded[^\n]*?|Training on\s+)\b([\d,]+)\s+(?:nb )?(?:training )?samples\b",
                            result.stdout, re.IGNORECASE)
        if {int(n.replace(",", "")) for n in counts} != {math.ceil(size / 1024)}:
            raise ValueError(f"Could not verify the training sample count for {folder.name}: "
                             f"{result.stdout[-500:]}")
        if not valid_dictionary(trained, dict_id):
            raise ValueError(f"Invalid dictionary for {folder.name}")
        trained.rename(destination)


def prepare(directory):
    raw = inputs(directory)
    if raw is None:
        return directory
    digest = hashlib.sha256()
    for name in SILESIA:
        digest.update(checksum(raw / name).encode())
    root = CACHE / digest.hexdigest()[:20]
    print(f"Preparing Silesia in {root}", flush=True)
    dictionaries = root / "silesia_1_dicts"
    dictionaries.mkdir(parents=True, exist_ok=True)
    with (root / ".prepare.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        for index, (name, size) in enumerate(SILESIA.items(), 1):
            print(f"Preparing {index}/{len(SILESIA)} · {name}", flush=True)
            for kib in SIZES:
                split_file(raw / name, root / f"silesia_{kib}" / name, kib)
            train(root / "silesia_1" / name, dictionaries / f"{name}.dict", 100000 + index, size)
    return root
