#!/usr/bin/env python3
"""Select layouts by fitted time-model throughput within resource/DRAM budgets.

Uniform layouts (n engines per set, k identical sets) are searched. Manual
layouts must also be uniform. Throughput uses the packed2B Silesia calibration and
sums independent sets; routing frequency and contention are not predicted.
DRAM traffic is a conservative bound evaluated at the estimated input rate.
Dictionary uses its own resource estimate and the same downstream time model,
ranking and DRAM feasibility logic as plain.
"""

from __future__ import annotations

import argparse
import json
import math
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Dict, List, Mapping, Optional, Sequence, Tuple

from . import resource_model
from . import throughput_model
from .lz_layout import MAX_SETS, MAX_TOTAL_ENGINES, parse_lz_sets

ROOT = Path(__file__).resolve().parents[2]
PROFILE_PATH = ROOT / "config" / "resource_tui_profiles.json"

MIB = 1024 * 1024
KIB = 1024
SOURCE_AXI_BYTES = 64
SRC_SIZE_BYTES_PER_FILE = 4
META_AXI_BYTES_PER_BLOCK = 64
USEFUL_WRITE_RATIO = 2.0


@dataclass(frozen=True)
class Application:
    key: str
    name: str
    scenario: str
    mode: str
    config_overrides: Dict[str, int]


def load_application_profiles(path: Path = PROFILE_PATH) -> Dict[str, Application]:
    if not path.is_file():
        return {}
    try:
        raw = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return {}
    entries = raw.get("applications", {}) if isinstance(raw, dict) else {}
    if not isinstance(entries, dict):
        return {}

    result: Dict[str, Application] = {}
    for key, value in entries.items():
        if not isinstance(value, dict):
            continue
        try:
            overrides = {
                str(name): int(item)
                for name, item in dict(value["config_overrides"]).items()
            }
            result[str(key)] = Application(
                key=str(key),
                name=str(value["name"]),
                scenario=str(value.get("scenario", "custom")),
                mode=str(value["mode"]),
                config_overrides=overrides,
            )
        except (KeyError, TypeError, ValueError):
            continue
    return result


APPLICATIONS: Dict[str, Application] = load_application_profiles()


@dataclass(frozen=True)
class BandwidthEstimate:
    target_frequency_mhz: float
    bytes_per_engine_cycle: float
    total_engines: int
    max_file_bytes: int
    block_bytes: int
    blocks_per_file: int
    source_read_ratio: float
    useful_write_ratio: float
    burst_padding_bytes_per_block: int
    burst_padding_ratio: float
    metadata_ratio: float
    traffic_factor: float
    max_input_gbs: float
    required_gbs: float
    platform_peak_gbs: Optional[float]
    budget_fraction: float
    budget_gbs: Optional[float]
    budget_percent: Optional[float]
    fits_budget: Optional[bool]


@dataclass(frozen=True)
class Candidate:
    layout: Tuple[int, ...]
    total_engines: int
    num_sets: int
    efficient_set_size: int
    status: str
    estimate: resource_model.Estimate
    bandwidth: BandwidthEstimate
    throughput: throughput_model.ThroughputEstimate
    feasible: bool
    binding_constraint: str


@dataclass(frozen=True)
class Recommendation:
    application: Application
    platform: resource_model.Platform
    config: Dict[str, int]
    budget_fraction: float
    target_frequency_mhz: float
    selected: Candidate
    alternatives: Tuple[Candidate, ...]
    candidates_examined: int


def application_config(
    application: Application, base_config: Optional[Mapping[str, int]] = None
) -> Dict[str, int]:
    if base_config is None:
        base_config = resource_model.read_config(resource_model.DEFAULT_CONFIG_PATH)
    config = {key: int(base_config[key]) for key in resource_model.CONFIG_KEYS}
    config.update(
        {key: int(value) for key, value in application.config_overrides.items()}
    )
    config = resource_model.fixed_burst_config(config)
    resource_model.validate_config(config)
    return config


def efficient_set_size(block_log: int) -> int:
    return throughput_model.efficient_set_size(1 << block_log)


def burst_padding_bytes_per_block(config: Mapping[str, int]) -> int:
    return (
        8 * int(config["LIT_HEADER_BURST_BEATS"])
        + 4 * 8 * int(config["LIT_ENC_BURST_BEATS"])
        + 8 * int(config["RAW_LITERAL_BURST_BEATS"])
        + 8 * int(config["SEQ_HEADER_BURST_BEATS"])
        + 16 * int(config["SEQ_PAYLOAD_BURST_BEATS"])
    )


def estimate_bandwidth(
    *,
    layout: Sequence[int],
    config: Mapping[str, int],
    platform: Optional[resource_model.Platform],
    budget_fraction: float,
    target_frequency_mhz: float = 300.0,
    bytes_per_engine_cycle: float = 2.0,
    input_mbps: Optional[float] = None,
    input_bytes: Optional[int] = None,
) -> BandwidthEstimate:
    if not math.isfinite(budget_fraction) or budget_fraction <= 0 or budget_fraction > 1:
        raise ValueError("budget_fraction must be in (0, 1]")
    if not math.isfinite(target_frequency_mhz) or target_frequency_mhz <= 0:
        raise ValueError("target_frequency_mhz must be positive")
    if not math.isfinite(bytes_per_engine_cycle) or bytes_per_engine_cycle <= 0:
        raise ValueError("bytes_per_engine_cycle must be positive")

    block_bytes = 1 << int(config["BLOCK_LOG"])
    max_file_bytes = (1 << int(config["MAX_FILE_LOG"])) if input_bytes is None else input_bytes
    if not isinstance(max_file_bytes, int) or not 0 < max_file_bytes <= (1 << int(config["MAX_FILE_LOG"])):
        raise ValueError("input bytes must be in [1, MAX_FILE capacity]")

    blocks_per_file = math.ceil(max_file_bytes / block_bytes)
    padded_source = math.ceil(max_file_bytes / SOURCE_AXI_BYTES) * SOURCE_AXI_BYTES
    source_read_ratio = (padded_source + SRC_SIZE_BYTES_PER_FILE) / max_file_bytes

    padding_per_block = burst_padding_bytes_per_block(config)
    burst_padding_ratio = padding_per_block * blocks_per_file / max_file_bytes
    metadata_ratio = META_AXI_BYTES_PER_BLOCK * blocks_per_file / max_file_bytes
    traffic_factor = (
        source_read_ratio + USEFUL_WRITE_RATIO + burst_padding_ratio + metadata_ratio
    )

    total_engines = sum(int(value) for value in layout)
    max_input_gbs = (
        total_engines * target_frequency_mhz * bytes_per_engine_cycle / 1000.0
    )
    if input_mbps is not None:
        if not math.isfinite(input_mbps) or input_mbps <= 0:
            raise ValueError("input throughput must be finite and positive")
        max_input_gbs = input_mbps / 1000.0
        bytes_per_engine_cycle = input_mbps / (total_engines * target_frequency_mhz)
    required_gbs = max_input_gbs * traffic_factor
    peak = (
        float(platform.dram_bw_gbps)
        if platform is not None and platform.dram_bw_gbps is not None
        else None
    )
    budget_gbs = peak * budget_fraction if peak is not None else None
    budget_percent = (
        100.0 * required_gbs / budget_gbs
        if budget_gbs is not None and budget_gbs > 0
        else None
    )
    fits = required_gbs <= budget_gbs if budget_gbs is not None else None

    return BandwidthEstimate(
        target_frequency_mhz=target_frequency_mhz,
        bytes_per_engine_cycle=bytes_per_engine_cycle,
        total_engines=total_engines,
        max_file_bytes=max_file_bytes,
        block_bytes=block_bytes,
        blocks_per_file=blocks_per_file,
        source_read_ratio=source_read_ratio,
        useful_write_ratio=USEFUL_WRITE_RATIO,
        burst_padding_bytes_per_block=padding_per_block,
        burst_padding_ratio=burst_padding_ratio,
        metadata_ratio=metadata_ratio,
        traffic_factor=traffic_factor,
        max_input_gbs=max_input_gbs,
        required_gbs=required_gbs,
        platform_peak_gbs=peak,
        budget_fraction=budget_fraction,
        budget_gbs=budget_gbs,
        budget_percent=budget_percent,
        fits_budget=fits,
    )


def _binding_constraint(
    estimate: resource_model.Estimate, bandwidth: Optional[BandwidthEstimate]
) -> str:
    utilizations: List[Tuple[float, str]] = []
    for name, value in estimate.kernel.items():
        if value.budget_percent is not None:
            utilizations.append((float(value.budget_percent), name))
    if bandwidth is not None and bandwidth.budget_percent is not None:
        utilizations.append((float(bandwidth.budget_percent), "DRAM_BW"))
    return max(utilizations)[1] if utilizations else "unknown"


def evaluate_candidate(
    *,
    mode: str,
    layout: Sequence[int],
    config: Mapping[str, int],
    platform: resource_model.Platform,
    budget_fraction: float,
    target_frequency_mhz: float,
    input_bytes: Optional[int] = None,
) -> Candidate:
    layout_tuple = tuple(int(value) for value in layout)
    if not layout_tuple or len(set(layout_tuple)) != 1:
        raise ValueError("All sets must have the same engine count")
    config = resource_model.fixed_burst_config(config)
    estimate = resource_model.estimate(
        mode=mode,
        layout=layout_tuple,
        config=config,
        platform=platform,
        budget_fraction=budget_fraction,
    )
    throughput = throughput_model.estimate(
        layout_tuple, config, target_frequency_mhz, input_bytes, mode)
    bandwidth = estimate_bandwidth(
        layout=layout_tuple,
        config=config,
        platform=platform,
        budget_fraction=budget_fraction,
        target_frequency_mhz=target_frequency_mhz,
        input_mbps=throughput.mbps,
        input_bytes=throughput.input_bytes,
    )
    resource_fit = all(
        value.fits_budget is not False for value in estimate.kernel.values()
    )
    bandwidth_fit = bandwidth.fits_budget is not False
    m_value = throughput_model.efficient_set_size(throughput.lookup_bytes)
    required_sets = math.ceil(sum(layout_tuple) / m_value)
    status = (
        "balanced"
        if len(layout_tuple) >= required_sets and max(layout_tuple) <= m_value
        else "below-95%-engine-efficiency"
    )
    return Candidate(
        layout=layout_tuple,
        total_engines=sum(layout_tuple),
        num_sets=len(layout_tuple),
        efficient_set_size=m_value,
        status=status,
        estimate=estimate,
        bandwidth=bandwidth,
        throughput=throughput,
        feasible=resource_fit and bandwidth_fit,
        binding_constraint=_binding_constraint(estimate, bandwidth),
    )


def recommend(
    *,
    application: Application,
    platform: resource_model.Platform,
    config: Optional[Mapping[str, int]] = None,
    budget_fraction: float = 0.25,
    target_frequency_mhz: float = 300.0,
    max_engines: int = 64,
    max_set_size: int = 6,
    input_bytes: Optional[int] = None,
) -> Recommendation:
    if max_engines < 1:
        raise ValueError("max_engines must be >= 1")
    max_engines = min(max_engines, MAX_TOTAL_ENGINES)
    if not 1 <= max_set_size <= throughput_model.MAX_SET_SIZE:
        raise ValueError("max_set_size must be in [1, 6] (measured range)")
    resolved = (
        application_config(application)
        if config is None
        else {key: int(config[key]) for key in resource_model.CONFIG_KEYS}
    )
    resolved = resource_model.fixed_burst_config(resolved)
    resource_model.validate_config(resolved)

    candidates: List[Candidate] = []
    for engines_per_set in range(1, min(max_set_size, max_engines) + 1):
        for num_sets in range(1, min(MAX_SETS, max_engines // engines_per_set) + 1):
            layout = (engines_per_set,) * num_sets
            candidates.append(
                evaluate_candidate(
                    mode=application.mode,
                    layout=layout,
                    config=resolved,
                    platform=platform,
                    budget_fraction=budget_fraction,
                    target_frequency_mhz=target_frequency_mhz,
                    input_bytes=input_bytes,
                )
            )

    feasible = [candidate for candidate in candidates if candidate.feasible]
    if not feasible:
        raise ValueError("no LZ_SETS layout fits the configured constraints")

    feasible.sort(
        key=lambda candidate: (
            candidate.throughput.mbps,
            -candidate.estimate.kernel['LUT'].raw,
            -candidate.total_engines,
        ),
        reverse=True,
    )
    selected = feasible[0]
    alternatives = tuple(feasible[1:4])
    return Recommendation(
        application=application,
        platform=platform,
        config=resolved,
        budget_fraction=budget_fraction,
        target_frequency_mhz=target_frequency_mhz,
        selected=selected,
        alternatives=alternatives,
        candidates_examined=len(candidates),
    )


def hardware_build_command(
    platform_arg: str, mode: str, lz_sets: str, config: Mapping[str, int], *,
    targets: Sequence[str] = ("build",), extra_defines: Sequence[str] = (),
) -> List[str]:
    parse_lz_sets(lz_sets)
    defines = [
        f"-D{resource_model.CONFIG_MACROS[key][0]}={int(config[key])}"
        for key in resource_model.CONFIG_KEYS
        if key not in resource_model.FIXED_BURSTS
    ]
    return [
        "make", *targets, "TARGET=hw", f"PLATFORM={platform_arg}",
        f"ZSTD_MODE={mode}", f"LZ_SETS={lz_sets}",
        "RESOURCE_CFG_DEFINES=" + " ".join([*defines, *extra_defines]),
    ]


def candidate_to_dict(candidate: Candidate) -> Dict[str, object]:
    return {
        "layout": list(candidate.layout),
        "lz_sets": candidate.estimate.lz_sets,
        "total_engines": candidate.total_engines,
        "num_sets": candidate.num_sets,
        "efficient_set_size": candidate.efficient_set_size,
        "status": candidate.status,
        "feasible": candidate.feasible,
        "binding_constraint": candidate.binding_constraint,
        "resource_estimate": asdict(candidate.estimate),
        "bandwidth_estimate": asdict(candidate.bandwidth) if candidate.bandwidth is not None else None,
        "throughput_estimate": asdict(candidate.throughput) if candidate.throughput is not None else None,
    }


def recommendation_to_dict(result: Recommendation) -> Dict[str, object]:
    return {
        "application": asdict(result.application),
        "platform": asdict(result.platform),
        "config": result.config,
        "budget_fraction": result.budget_fraction,
        "target_frequency_mhz": result.target_frequency_mhz,
        "candidates_examined": result.candidates_examined,
        "search_scope": "uniform n-by-k layouts only; throughput-ranked",
        "selected": candidate_to_dict(result.selected),
        "alternatives": [candidate_to_dict(value) for value in result.alternatives],
    }


def _format_candidate(candidate: Candidate, budget_fraction: float) -> str:
    lines = [
        "LZ_SETS=%s  N=%d  K=%d  status=%s  binding=%s"
        % (
            candidate.estimate.lz_sets,
            candidate.total_engines,
            candidate.num_sets,
            candidate.status,
            candidate.binding_constraint,
        ),
        "Predicted input: %.2f MB/s @ %.1f MHz (%.2f MB/s @300; input %d B, effective block %d B)"
        % (candidate.throughput.mbps, candidate.throughput.target_frequency_mhz,
           candidate.throughput.mbps_300, candidate.throughput.input_bytes,
           candidate.throughput.lookup_bytes),
        "Model notes: " + "; ".join(candidate.throughput.warnings),
        resource_model.format_resource_table(
            candidate.estimate.kernel, budget_fraction
        ),
    ]
    bandwidth = candidate.bandwidth
    if bandwidth is not None:
        budget = ("budget unspecified" if bandwidth.budget_gbs is None else
                  f"{bandwidth.budget_gbs:.3f} GB/s budget ({bandwidth.budget_percent:.2f}%)")
        lines.append(f"DRAM BW upper bound @ {bandwidth.target_frequency_mhz:.1f} MHz: "
                     f"{bandwidth.required_gbs:.3f} GB/s / {budget}, traffic {bandwidth.traffic_factor:.3f}x")
    return "\n".join(lines)


def representative_input_bytes(kib):
    if kib is None:
        return None
    if not math.isfinite(kib) or kib <= 0 or not float(kib*1024).is_integer():
        raise ValueError('input KiB must be positive and represent a whole number of bytes')
    return int(kib*1024)


def parse_args(argv: Optional[Sequence[str]] = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    default_platform = next(iter(resource_model.PLATFORMS), None)
    parser.add_argument(
        "--platform",
        choices=tuple(resource_model.PLATFORMS),
        default=default_platform,
        help="platform preset loaded from config/resource_tui_profiles.json",
    )
    default_application = next(iter(APPLICATIONS), None)
    parser.add_argument(
        "--application",
        choices=tuple(APPLICATIONS),
        default=default_application,
        help="application preset loaded from config/resource_tui_profiles.json",
    )
    parser.add_argument(
        "--config", type=Path, default=resource_model.DEFAULT_CONFIG_PATH
    )
    parser.add_argument("--budget-fraction", type=float, default=0.25)
    parser.add_argument("--target-frequency-mhz", type=float, default=300.0)
    parser.add_argument("--max-engines", type=int, default=64)
    parser.add_argument("--max-set-size", type=int, default=6)
    parser.add_argument("--input-kib", type=float, help="representative input KiB; default MAX_FILE capacity")
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--list-applications", action="store_true")
    return parser.parse_args(argv)


def main(argv: Optional[Sequence[str]] = None) -> int:
    args = parse_args(argv)
    try:
        if args.list_applications:
            for key, application in APPLICATIONS.items():
                print(
                    "%s: %s | mode=%s | %s"
                    % (
                        key,
                        application.name,
                        application.mode,
                        application.scenario,
                    )
                )
            return 0

        if not args.config.is_file():
            raise ValueError("configuration file not found: %s" % args.config)
        if args.platform is None or args.application is None:
            raise ValueError(
                "no platform/application profiles are available; check "
                "config/resource_tui_profiles.json"
            )
        base = resource_model.read_config(args.config)
        application = APPLICATIONS[args.application]
        config = application_config(application, base)
        result = recommend(
            application=application,
            platform=resource_model.PLATFORMS[args.platform],
            config=config,
            budget_fraction=args.budget_fraction,
            target_frequency_mhz=args.target_frequency_mhz,
            max_engines=args.max_engines,
            max_set_size=args.max_set_size,
            input_bytes=representative_input_bytes(args.input_kib),
        )
        if args.json:
            print(json.dumps(recommendation_to_dict(result), indent=2, sort_keys=True))
        else:
            print("Application: %s" % result.application.name)
            print("Platform: %s" % result.platform.name)
            print("Candidates examined: %d" % result.candidates_examined)
            print(_format_candidate(result.selected, result.budget_fraction))
            if result.alternatives:
                print("\nAlternatives:")
                for alternative in result.alternatives:
                    print(
                        "- LZ_SETS=%s N=%d K=%d binding=%s"
                        % (
                            alternative.estimate.lz_sets,
                            alternative.total_engines,
                            alternative.num_sets,
                            alternative.binding_constraint,
                        )
                    )
        return 0
    except (OSError, ValueError) as error:
        print("error: %s" % error)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
