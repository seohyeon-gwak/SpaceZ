"""Run and verify Silesia benchmarks on the hardware builds."""

import json
import math
import os
import re
import subprocess
from pathlib import Path

from benchmark_cases import BUILD_FORMAT, CASES, artifact_hashes, checksum

# Original Silesia file sizes in bytes, in measurement order.
SILESIA = {
    "dickens": 10192446,
    "mozilla": 51220480,
    "mr": 9970564,
    "nci": 33553445,
    "ooffice": 6152192,
    "osdb": 10085684,
    "reymont": 6627202,
    "samba": 21606400,
    "sao": 7251944,
    "webster": 41458703,
    "xml": 5345280,
    "x-ray": 8474240,
}


def prepare_dictionaries(corpus, build, output):
    print("Converting 12 Cloudflare dictionaries to .kdict", flush=True)
    folder = output / "dictionaries"
    folder.mkdir(exist_ok=True)
    rows = []
    fingerprints = {}
    for name in SILESIA:
        source = corpus / "silesia_1_dicts" / (name + ".dict")
        chunks = corpus / "silesia_1" / name
        if not chunks.is_dir() or not source.is_file():
            raise ValueError(f"Cloudflare requires the chunk directory {chunks} and dictionary {source}")
        compiled = folder / (name + ".kdict")
        subprocess.run([str(build / "kernel_dict_builder"), str(source), str(compiled)], check=True)
        if not compiled.is_file() or not compiled.stat().st_size:
            raise ValueError(f"Missing converted dictionary: {compiled}")
        fingerprints[name] = {"dict_sha256": checksum(source), "kdict_sha256": checksum(compiled)}
        fields = [name, str(chunks), str(source), str(compiled), str(output)]
        if any("\t" in field or "\n" in field for field in fields):
            raise ValueError("Dictionary job paths cannot contain tabs or newlines")
        rows.append("\t".join(fields))
    jobs = output / "jobs.tsv"
    jobs.write_text("\n".join(rows) + "\n")
    return jobs, fingerprints


def one_match(pattern, text):
    matches = re.findall(pattern, text, re.MULTILINE)
    if len(matches) != 1:
        raise ValueError(f"Expected one host result matching {pattern!r}, found {len(matches)}")
    return matches[0]


def positive_seconds(value):
    seconds = float(value)
    if not math.isfinite(seconds) or seconds <= 0:
        raise ValueError(f"Invalid hardware timing: {value}")
    return seconds


def host_records(text, prefix):
    return [dict(field.split("=", 1) for field in line.split()[1:])
            for line in text.splitlines() if line.startswith(prefix + " ")]


def parse_pass(text, block_kib, dictionary):
    if not text.rstrip().endswith("\nDONE") or "verification failed" in text.lower():
        raise ValueError("Host did not finish verifying all frames")
    per_dataset = {}
    if dictionary:
        chain = host_records(text, "CHAIN_PASS")
        records = host_records(text, "DATASET_RESULT")
        if (len(chain) != 1 or int(chain[0]["datasets"]) != len(SILESIA) or chain[0]["pass"] != "1"
                or [record["dataset"] for record in records] != list(SILESIA)):
            raise ValueError("Expected one ordered pass through all 12 Silesia dictionaries")
        seconds = positive_seconds(chain[0]["wall_seconds"])
        for r in records:
            name = r["dataset"]
            size = SILESIA[name]
            out = int(r["compressed_bytes"])
            if (r["verified"] != "1" or r["pass"] != "1" or int(r["input_bytes"]) != size
                    or int(r["files"]) != math.ceil(size / 1024) or out <= 0):
                raise ValueError(f"Unexpected frame totals or verification failure for {name}")
            per_dataset[name] = {"input_bytes": size, "compressed_bytes": out,
                                 "files": int(r["files"]), "device_seconds": positive_seconds(r["device_seconds"])}
        input_bytes = int(chain[0]["input_bytes"])
        compressed = sum(item["compressed_bytes"] for item in per_dataset.values())
        files = sum(item["files"] for item in per_dataset.values())
    else:
        seconds = positive_seconds(one_match(r"^FPGA kernel execution time: (\S+) s$", text))
        input_bytes, compressed = map(int, one_match(r"^Total input: (\d+) B; total \.zst output: (\d+) B$", text))
        files = int(one_match(
            r"^Stage: assembling(?:, writing)? and verifying (\d+) (?:frames in memory|output files)$",
            text,
        ))
    if (input_bytes != sum(SILESIA.values()) or compressed <= 0 or
            files != sum(math.ceil(size / (1024 * block_kib)) for size in SILESIA.values())):
        raise ValueError(f"Incomplete Silesia corpus or wrong chunk size: {files} frames, {input_bytes} bytes")

    bw = host_records(text, "EXTERNAL_MEMORY")
    if len(bw) != 1:
        raise ValueError("Missing aggregate EXTERNAL_MEMORY record; refresh the benchmark host")
    external_bytes = int(bw[0]["bytes"])
    device_seconds = positive_seconds(bw[0]["device_seconds"])
    if external_bytes < input_bytes:
        raise ValueError("Invalid external traffic byte count")
    if dictionary and not math.isclose(device_seconds, sum(d["device_seconds"] for d in per_dataset.values()),
                                       rel_tol=0.0, abs_tol=1e-8):
        raise ValueError("Aggregate device timing disagrees with the 12 dictionary events")
    return {"seconds": seconds, "throughput_mbps": input_bytes / 1e6 / seconds, "verified": True,
            "input_bytes": input_bytes, "compressed_bytes": compressed, "files": files,
            "external_bytes": external_bytes, "external_device_seconds": device_seconds,
            "external_bw_gbps": external_bytes / 1e9 / device_seconds, "datasets": per_dataset}


def measurement_host(build):
    build = Path(build).resolve()
    host = build / "zstd_compress"
    original = json.loads((build / "build.json").read_text())
    if original.get("format") != BUILD_FORMAT:
        raise ValueError(f"{build}: unsupported benchmark build format")
    sidecar = build / "benchmark_host.json"
    if (build / "benchmark_host").exists() or sidecar.exists():
        host = build / "benchmark_host"
        if not host.is_file() or not sidecar.is_file():
            raise ValueError(f"{build}: incomplete measurement host; rerun --hosts-only")
        metadata = json.loads(sidecar.read_text())
        if (metadata.get("command") != original["command"]
                or metadata.get("xclbin_sha256") != checksum(build / "zstd_comp.xclbin")
                or metadata.get("host_sha256") != checksum(host)):
            raise ValueError(f"{build}: measurement host does not match its build")
    probe = subprocess.run([str(host), "--benchmark-host-version"], capture_output=True, text=True)
    if probe.returncode or probe.stdout.strip() != "spacez-benchmark-host-v1":
        raise RuntimeError(f"Could not use {host}: {probe.stderr.strip()}\n"
                           "Source XRT and refresh the host with experiments/build.py --hosts-only.")
    return host


def measure_case(case_name, build_dir, corpus_dir, output_dir, *, expected_hashes):
    """Run and verify one pass without warmup."""
    _, block_kib = CASES[case_name]
    dictionary = case_name == "01-cloudflare-dict"
    build, corpus, output = (Path(path).resolve() for path in (build_dir, corpus_dir, output_dir))
    chunks = corpus / f"silesia_{block_kib}"
    if not chunks.is_dir():
        raise ValueError(f"Missing chunked corpus directory {chunks}")
    if chunks == output or chunks in output.parents:
        raise ValueError(f"Choose a measurement output directory outside the input tree {chunks}")
    output.mkdir(parents=True, exist_ok=True)
    if artifact_hashes(build, dictionary) != expected_hashes:
        raise ValueError(f"{build}: build artifacts changed after validation")
    host = measurement_host(build)
    kernel = build / "zstd_comp.xclbin"
    fingerprints = {"host": str(host), "host_sha256": checksum(host), "xclbin_sha256": expected_hashes[kernel.name]}
    argv = [str(host), str(kernel)]
    if dictionary:
        jobs, dictionaries = prepare_dictionaries(corpus, build, output)
        fingerprints["dictionaries"] = dictionaries
        argv.extend([str(jobs), "1"])
    env = dict(os.environ, ZSTD_INPUT_DIR=str(chunks), ZSTD_QUIET="1", ZSTD_BENCHMARK="1")
    env.pop("ZSTD_OUTPUT_DIR", None)
    env.pop("XCL_EMULATION_MODE", None)
    env.setdefault("ZSTD_DEVICE_NAME", "xilinx_u55c_gen3x16_xdma_base_3")
    log = output / "run-1.log"
    print(f"  {case_name}: {log}", flush=True)
    with log.open("w") as stream:
        result = subprocess.run(argv, env=env, cwd=output, stdout=stream, stderr=subprocess.STDOUT)
    if result.returncode != 0:
        raise RuntimeError(f"{case_name} failed (exit {result.returncode}); see {log}")
    try:
        run = parse_pass(log.read_text(errors="replace"), block_kib, dictionary)
    except (KeyError, ValueError) as exc:
        raise ValueError(f"{case_name}: {exc}; see {log}") from exc
    run["run"] = 1
    temp = log.with_suffix(".tmp")
    temp.write_text(json.dumps(run, indent=2) + "\n")
    temp.replace(log.with_suffix(".json"))

    return {"case": case_name, "runs": [run], "warmups": 0, "verified": True, "files": run["files"],
            "input_bytes": run["input_bytes"], "compressed_bytes": run["compressed_bytes"],
            "compression_ratio": run["input_bytes"] / run["compressed_bytes"],
            "throughput_mbps": run["throughput_mbps"], "external_bw_gbps": run["external_bw_gbps"],
            "external_bytes": run["external_bytes"], **fingerprints}
