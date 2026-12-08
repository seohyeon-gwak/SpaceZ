#!/usr/bin/env python3
"""Post-route resource estimator for the packed two-byte kernel.

BRAM is reported in RAMB36 equivalents. Dictionary mode adds its calibrated
resource delta to the plain estimate.
"""

from __future__ import annotations

import argparse
import csv
import json
import math
import re
import sys
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Dict, Iterable, List, Mapping, Optional, Sequence, Tuple


ROOT = Path(__file__).resolve().parents[2]
DEFAULT_CONFIG_PATH = ROOT / "src" / "zstd_config.hpp"
from .lz_layout import format_lz_sets, parse_lz_sets, validate_engine_count
from .resource_model_packed import COEFFICIENT_PATH, predict as packed_predict



CONFIG_KEYS = (
    "WINDOW_LOG",
    "BLOCK_LOG",
    "CHAIN_LOG",
    "HASH_TABLE_LOG",
    "SRC_SHORT_HASH_LOG",
    "SRC_LONG_HASH_LOG",
    "DICT_CAPACITY_LOG",
    "MAX_FILE_LOG",
    "LIT_HEADER_BURST_BEATS",
    "LIT_ENC_BURST_BEATS",
    "RAW_LITERAL_BURST_BEATS",
    "SEQ_HEADER_BURST_BEATS",
    "SEQ_PAYLOAD_BURST_BEATS",
)

CONFIG_MACROS = {
    "WINDOW_LOG": ("ZSTD_CFG_WINDOW_LOG",),
    "BLOCK_LOG": ("ZSTD_CFG_BLOCK_LOG",),
    "CHAIN_LOG": ("ZSTD_CFG_CHAIN_LOG",),
    "HASH_TABLE_LOG": ("ZSTD_CFG_HASH_TABLE_LOG",),
    "SRC_SHORT_HASH_LOG": ("ZSTD_CFG_SRC_SHORT_HASH_LOG",),
    "SRC_LONG_HASH_LOG": ("ZSTD_CFG_SRC_LONG_HASH_LOG",),
    "DICT_CAPACITY_LOG": ("ZSTD_CFG_DICT_CAPACITY_LOG",),
    "MAX_FILE_LOG": ("ZSTD_CFG_MAX_FILE_LOG",),
    "LIT_HEADER_BURST_BEATS": (
        "ZSTD_CFG_LIT_HEADER_BURST_BEATS",
        "LIT_HEADER_BURST_BEATS",
    ),
    "LIT_ENC_BURST_BEATS": (
        "ZSTD_CFG_LIT_ENC_BURST_BEATS",
        "LIT_ENC_BURST_BEATS",
    ),
    "RAW_LITERAL_BURST_BEATS": (
        "ZSTD_CFG_RAW_LITERAL_BURST_BEATS",
        "RAW_LITERAL_BURST_BEATS",
    ),
    "SEQ_HEADER_BURST_BEATS": (
        "ZSTD_CFG_SEQ_HEADER_BURST_BEATS",
        "SEQ_HEADER_BURST_BEATS",
    ),
    "SEQ_PAYLOAD_BURST_BEATS": (
        "ZSTD_CFG_SEQ_PAYLOAD_BURST_BEATS",
        "SEQ_PAYLOAD_BURST_BEATS",
    ),
}

CONFIG_FLAGS = {
    "WINDOW_LOG": "window-log",
    "BLOCK_LOG": "block-log",
    "CHAIN_LOG": "chain-log",
    "HASH_TABLE_LOG": "hash-table-log",
    "SRC_SHORT_HASH_LOG": "src-short-hash-log",
    "SRC_LONG_HASH_LOG": "src-long-hash-log",
    "DICT_CAPACITY_LOG": "dict-capacity-log",
    "MAX_FILE_LOG": "max-file-log",
    "LIT_HEADER_BURST_BEATS": "lit-header-burst-beats",
    "LIT_ENC_BURST_BEATS": "lit-enc-burst-beats",
    "RAW_LITERAL_BURST_BEATS": "raw-literal-burst-beats",
    "SEQ_HEADER_BURST_BEATS": "seq-header-burst-beats",
    "SEQ_PAYLOAD_BURST_BEATS": "seq-payload-burst-beats",
}

FIXED_BURSTS = json.loads(COEFFICIENT_PATH.read_text())["fixed_bursts"]


def fixed_burst_config(config: Mapping[str, int]) -> Dict[str, int]:
    return {**config, **FIXED_BURSTS}



@dataclass(frozen=True)
class Platform:
    key: str
    name: str
    scenario: str
    lut: float
    ff: float
    bram36: float
    uram288: float
    dsp: float
    dram_bw_gbps: Optional[float]


PLATFORMS = {
    "u55c": Platform(
        key="u55c",
        name="Alveo U55C",
        scenario="Cloudflare / network / SmartNIC",
        lut=1_303_680,
        ff=2_607_360,
        bram36=2_016,
        uram288=960,
        dsp=9_024,
        dram_bw_gbps=460.0,
    ),
    "smartssd": Platform(
        key="smartssd",
        name="SmartSSD Gen2 / Versal Prime VM1802",
        scenario="RocksDB / computational storage",
        lut=900_000,
        ff=1_800_000,
        bram36=34.0 * 1024.0 / 36.0,
        uram288=130.0 * 1024.0 / 288.0,
        dsp=1_968,
        dram_bw_gbps=102.0,
    ),
    "ku15p": Platform(
        key="ku15p",
        name="Kintex UltraScale+ KU15P",
        scenario="ZFS",
        lut=522_720,
        ff=1_045_440,
        bram36=984,
        uram288=128,
        dsp=1_968,
        dram_bw_gbps=None,
    ),
    "versal-edge": Platform(
        key="versal-edge",
        name="Versal AI Edge",
        scenario="zram / embedded",
        lut=521_000,
        ff=1_042_000,
        bram36=21.1 * 1024.0 / 36.0,
        uram288=74.3 * 1024.0 / 288.0,
        dsp=1_312,
        dram_bw_gbps=76.8,
    ),
}


RESOURCE_ORDER = ("LUT", "FF", "BRAM36", "URAM288", "DSP")
RESOURCE_UNITS = {
    "LUT": "count",
    "FF": "count",
    "BRAM36": "BRAM36-equivalent tiles",
    "URAM288": "URAM288 blocks",
    "DSP": "DSP slices",
}


@dataclass(frozen=True)
class ResourceValue:
    raw: float
    guardband_percent: float
    safe: float
    capacity: Optional[float]
    device_percent: Optional[float]
    safe_device_percent: Optional[float]
    budget_percent: Optional[float]
    fits_budget: Optional[bool]
    unit: str


@dataclass(frozen=True)
class Estimate:
    model_version: str
    profile: str
    mode: str
    lz_sets: str
    total_engines: int
    num_sets: int
    config: Dict[str, int]
    platform: Optional[Dict[str, object]]
    budget_fraction: float
    budget_basis: str
    kernel: Dict[str, ResourceValue]
    full_bitstream: Optional[Dict[str, ResourceValue]]
    warnings: Tuple[str, ...]


def read_config(path: Path) -> Dict[str, int]:
    text = path.read_text(encoding="utf-8", errors="replace")
    result: Dict[str, int] = {}
    missing = []
    for key, macro_names in CONFIG_MACROS.items():
        value = None
        for macro_name in macro_names:
            match = re.search(
                r"^\s*#\s*define\s+%s\s+([0-9]+)(?:[uUlL]*)\b"
                % re.escape(macro_name),
                text,
                flags=re.MULTILINE,
            )
            if match:
                value = int(match.group(1))
                break
        if value is None:
            missing.append("/".join(macro_names))
        else:
            result[key] = value
    if missing:
        raise ValueError(
            "configuration macros missing from %s: %s"
            % (path, ", ".join(missing))
        )
    return result


def validate_config(config: Mapping[str, int]) -> None:
    if any(type(config[k]) is not int or config[k] < 0 for k in CONFIG_KEYS):
        raise ValueError("configuration values must be nonnegative integers")
    if not 6 <= config["BLOCK_LOG"] <= 17:
        raise ValueError("BLOCK_LOG must be 6..17")
    if config["WINDOW_LOG"] >= 32:
        raise ValueError("WINDOW_LOG must be below 32")
    if not 9 <= config["MAX_FILE_LOG"] <= 39:
        raise ValueError("MAX_FILE_LOG must leave 1..31 epoch bits (9..39)")
    if config["WINDOW_LOG"] < 10 and config["MAX_FILE_LOG"] > config["WINDOW_LOG"]:
        raise ValueError("Multi-segment frames require WINDOW_LOG >= 10")
    if config["BLOCK_LOG"] > config["WINDOW_LOG"]:
        raise ValueError("BLOCK_LOG must be <= WINDOW_LOG")
    if config["MAX_FILE_LOG"] < config["WINDOW_LOG"]:
        raise ValueError("MAX_FILE_LOG must be >= WINDOW_LOG")
    if config["MAX_FILE_LOG"] < config["DICT_CAPACITY_LOG"]:
        raise ValueError("MAX_FILE_LOG must be >= DICT_CAPACITY_LOG")
    if (config["CHAIN_LOG"] == 0) != (config["SRC_SHORT_HASH_LOG"] == 0):
        raise ValueError("CHAIN_LOG and SRC_SHORT_HASH_LOG must be disabled together")
    if (config["HASH_TABLE_LOG"] == 0) != (config["SRC_LONG_HASH_LOG"] == 0):
        raise ValueError(
            "HASH_TABLE_LOG and SRC_LONG_HASH_LOG must be disabled together"
        )
    if config["SRC_SHORT_HASH_LOG"] > config["CHAIN_LOG"]:
        raise ValueError("SRC_SHORT_HASH_LOG must be <= CHAIN_LOG")
    if config["SRC_LONG_HASH_LOG"] > config["HASH_TABLE_LOG"]:
        raise ValueError("SRC_LONG_HASH_LOG must be <= HASH_TABLE_LOG")
    if config["CHAIN_LOG"] == 0 and config["HASH_TABLE_LOG"] == 0:
        raise ValueError("at least one hash lane must be enabled")
    if not 6 <= config["DICT_CAPACITY_LOG"] < 32:
        raise ValueError("DICT_CAPACITY_LOG must be 6..31")
    for key in ("CHAIN_LOG", "HASH_TABLE_LOG"):
        if config[key] and not 3 <= config[key] < 32:
            raise ValueError("Enabled %s must be 3..31" % key)
    for key in FIXED_BURSTS:
        value = config[key]
        if value < 1 or value > 256 or value & (value - 1):
            raise ValueError("%s must be a power of two in [1, 256]" % key)
    for key, capacity in (("RAW_LITERAL_BURST_BEATS", (1 << config["BLOCK_LOG"]) // 8),
                          ("SEQ_HEADER_BURST_BEATS", 32),
                          ("SEQ_PAYLOAD_BURST_BEATS", (1 << config["BLOCK_LOG"]) // 16)):
        if capacity == 0 or capacity % config[key]:
            raise ValueError("%s must divide its block/slot capacity (%d beats)" % (key, capacity))


def raw_kernel_resources(
    mode: str, layout: Sequence[int], config: Mapping[str, int]
) -> Tuple[str, Dict[str, float], List[str]]:
    validate_engine_count(sum(layout))
    validate_config(config)
    if mode == "dictionary":
        from .resource_model_dictionary import predict as dictionary_predict
        return dictionary_predict(layout, config)
    return packed_predict(mode, layout, config)


def platform_capacities(platform: Optional[Platform]) -> Dict[str, Optional[float]]:
    if platform is None:
        return {key: None for key in RESOURCE_ORDER}
    return {
        "LUT": platform.lut,
        "FF": platform.ff,
        "BRAM36": platform.bram36,
        "URAM288": platform.uram288,
        "DSP": platform.dsp,
    }


def resource_values(
    raw: Mapping[str, float],
    platform: Optional[Platform],
    budget_fraction: Optional[float],
    guardband_percent: float = 0.0,
) -> Dict[str, ResourceValue]:
    if not math.isfinite(guardband_percent) or guardband_percent < 0:
        raise ValueError("guardband percent must be finite and non-negative")
    capacities = platform_capacities(platform)
    result: Dict[str, ResourceValue] = {}
    for resource in RESOURCE_ORDER:
        value = float(raw[resource])
        guardband = guardband_percent
        safe = (
            value
            if guardband == 0
            else math.ceil(value * (1.0 + guardband / 100.0))
        )
        capacity = capacities[resource]
        if capacity is None or capacity <= 0:
            device_percent = None
            safe_device_percent = None
            budget_percent = None
            fits = None
        else:
            device_percent = 100.0 * value / capacity
            safe_device_percent = 100.0 * safe / capacity
            if budget_fraction is None:
                budget_percent = None
                fits = None
            else:
                budget_percent = 100.0 * safe / (capacity * budget_fraction)
                fits = safe <= capacity * budget_fraction
        result[resource] = ResourceValue(
            raw=value,
            guardband_percent=guardband,
            safe=float(safe),
            capacity=capacity,
            device_percent=device_percent,
            safe_device_percent=safe_device_percent,
            budget_percent=budget_percent,
            fits_budget=fits,
            unit=RESOURCE_UNITS[resource],
        )
    return result


def estimate(
    mode: str,
    layout: Sequence[int],
    config: Mapping[str, int],
    platform: Optional[Platform],
    budget_fraction: float,
    guardband_percent: float = 0.0,
) -> Estimate:
    if mode not in ("plain", "dictionary"):
        raise ValueError("mode must be plain or dictionary")
    if budget_fraction <= 0 or budget_fraction > 1:
        raise ValueError("budget fraction must be in (0, 1]")
    profile, raw_kernel, warnings = raw_kernel_resources(mode, layout, config)
    full_raw = None
    if platform is not None:
        warnings.append("Kernel-only model; platform shell is not predicted. "
                        "Physical mapping was calibrated on U55C with Vitis 2023.2; "
                        "other-device utilization is a capacity comparison only")

    unique_warnings = tuple(dict.fromkeys(warnings))
    return Estimate(
        model_version=profile,
        profile=profile,
        mode=mode,
        lz_sets=format_lz_sets(layout),
        total_engines=sum(layout),
        num_sets=len(layout),
        config={key: int(config[key]) for key in CONFIG_KEYS},
        platform=asdict(platform) if platform is not None else None,
        budget_fraction=budget_fraction,
        budget_basis="raw_prediction" if guardband_percent == 0 else "guardband_upper",
        kernel=resource_values(raw_kernel, platform, budget_fraction, guardband_percent),
        full_bitstream=(
            resource_values(full_raw, platform, None, guardband_percent)
            if full_raw is not None
            else None
        ),
        warnings=unique_warnings,
    )



CSV_CONFIG_COLUMNS = {
    "WINDOW_LOG": "window_log",
    "BLOCK_LOG": "block_log",
    "CHAIN_LOG": "chain_log",
    "HASH_TABLE_LOG": "hash_table_log",
    "SRC_SHORT_HASH_LOG": "src_short_hash_log",
    "SRC_LONG_HASH_LOG": "src_long_hash_log",
    "DICT_CAPACITY_LOG": "dict_capacity_log",
    "MAX_FILE_LOG": "max_file_log",
    "LIT_HEADER_BURST_BEATS": "lit_header_burst_beats",
    "LIT_ENC_BURST_BEATS": "lit_enc_burst_beats",
    "RAW_LITERAL_BURST_BEATS": "raw_literal_burst_beats",
    "SEQ_HEADER_BURST_BEATS": "seq_header_burst_beats",
    "SEQ_PAYLOAD_BURST_BEATS": "seq_payload_burst_beats",
}

CSV_RESOURCE_COLUMNS = {
    "LUT": "kernel_lut",
    "FF": "kernel_ff",
    "BRAM36": "kernel_bram36_equiv",
    "URAM288": "kernel_uram",
    "DSP": "kernel_dsp",
}


def validate_csvs(paths: Iterable[Path]) -> int:
    all_errors: Dict[str, List[float]] = {key: [] for key in RESOURCE_ORDER}
    print(
        "build,lz_sets,resource,actual,predicted,error,error_percent,profile"
    )
    writer = csv.writer(sys.stdout, lineterminator="\n")
    row_count = 0
    for path in paths:
        with path.open(newline="", encoding="utf-8") as handle:
            for row in csv.DictReader(handle):
                if row.get("status") not in ("complete", "reused"):
                    continue
                config = {
                    key: int(row[key] if key in row else row[column])
                    for key, column in CSV_CONFIG_COLUMNS.items()
                }
                text = row["lz_sets"].strip()
                if text.startswith("("):
                    layout = parse_lz_sets(text)
                else:
                    layout = tuple(int(n) for n in text.split(","))
                profile, predicted, _warnings = raw_kernel_resources(
                    row.get("mode", "plain"), layout, config
                )
                row_count += 1
                for resource, column in CSV_RESOURCE_COLUMNS.items():
                    sweep_column = {"BRAM36": "BRAM", "URAM288": "URAM"}.get(resource, resource)
                    actual = float(row[column] if column in row else row[sweep_column])
                    estimate_value = predicted[resource]
                    error = estimate_value - actual
                    error_percent = 100.0 * error / actual if actual else 0.0
                    all_errors[resource].append(abs(error_percent))
                    writer.writerow((
                        row.get("id", row.get("build_name", path.name)),
                        format_lz_sets(layout), resource, f"{actual:.6f}",
                        f"{estimate_value:.6f}", f"{error:+.6f}",
                        f"{error_percent:+.6f}", profile,
                    ))
    if row_count == 0:
        raise ValueError("no complete routed rows found")
    print("summary")
    for resource in RESOURCE_ORDER:
        values = all_errors[resource]
        print(
            "%s: n=%d MAPE=%.3f%% max_abs_error=%.3f%%"
            % (resource, len(values), sum(values) / len(values), max(values))
        )
    return 0



def number(value: Optional[float], digits: int = 1) -> str:
    if value is None:
        return "-"
    if abs(value - round(value)) < 1e-9:
        return f"{int(round(value)):,}"
    return f"{value:,.{digits}f}"


def percent(value: Optional[float]) -> str:
    return "-" if value is None else f"{value:.2f}%"


def format_resource_table(
    resources: Mapping[str, ResourceValue], budget_fraction: Optional[float]
) -> str:
    budget_header = (
        "%g%% budget used" % (100.0 * budget_fraction)
        if budget_fraction is not None
        else "DSE budget used"
    )
    show_margin = any(item.guardband_percent > 0 for item in resources.values())
    headers = (
        "Resource",
        "Raw",
        "Guard",
        "Safe",
        "Capacity",
        "Device%",
        "Safe%",
        budget_header,
        "Fit",
    ) if show_margin else (
        "Resource", "Predicted", "Capacity", "Device%", budget_header, "Fit"
    )
    rows = []
    for key in RESOURCE_ORDER:
        item = resources[key]
        fit_label = "YES" if item.fits_budget else ("NO" if item.fits_budget is False else "-")
        rows.append((
                key,
                number(item.raw),
                f"{item.guardband_percent:.0f}%",
                number(item.safe),
                number(item.capacity),
                percent(item.device_percent),
                percent(item.safe_device_percent),
                percent(item.budget_percent),
                fit_label,
            ) if show_margin else (
                key, number(item.raw), number(item.capacity),
                percent(item.device_percent), percent(item.budget_percent), fit_label,
            ))
    widths = [
        max(len(headers[index]), *(len(row[index]) for row in rows))
        for index in range(len(headers))
    ]
    output = [
        "  ".join(headers[index].ljust(widths[index]) for index in range(len(headers))),
        "  ".join("-" * width for width in widths),
    ]
    for row in rows:
        output.append(
            "  ".join(
                row[index].ljust(widths[index])
                if index in (0, len(row) - 1)
                else row[index].rjust(widths[index])
                for index in range(len(row))
            )
        )
    return "\n".join(output)


def estimate_to_json(result: Estimate) -> str:
    return json.dumps(asdict(result), indent=2, sort_keys=True)


def format_estimate(result: Estimate, config_source: str) -> str:
    config = result.config
    platform_name = result.platform["name"] if result.platform else "none"
    dram_bw = result.platform["dram_bw_gbps"] if result.platform else None
    lines = [
        "Model: %s" % result.model_version,
        "Profile: %s" % result.profile,
        "Mode / LZ_SETS: %s / %s (N=%d, S=%d)"
        % (result.mode, result.lz_sets, result.total_engines, result.num_sets),
        "Config source: %s" % config_source,
        (
            "Config: w={WINDOW_LOG}, b={BLOCK_LOG}, c={CHAIN_LOG}, "
            "h={HASH_TABLE_LOG}, ss={SRC_SHORT_HASH_LOG}, "
            "sl={SRC_LONG_HASH_LOG}, d={DICT_CAPACITY_LOG}, m={MAX_FILE_LOG}"
        ).format(**config),
        "Burst: lit_header={LIT_HEADER_BURST_BEATS}, "
        "lit_enc={LIT_ENC_BURST_BEATS}, raw={RAW_LITERAL_BURST_BEATS}, "
        "seq_header={SEQ_HEADER_BURST_BEATS}, "
        "seq_payload={SEQ_PAYLOAD_BURST_BEATS}".format(**config),
        "Platform: %s%s"
        % (
            platform_name,
            " / DRAM BW %s GB/s" % number(float(dram_bw))
            if dram_bw is not None
            else "",
        ),
        "DSE budget: %.1f%% of platform capacity" % (100.0 * result.budget_fraction),
        "Budget basis: %s" % (
            "raw prediction (no guardband)"
            if result.budget_basis == "raw_prediction"
            else "explicit guardband upper (+%g%%)" % result.kernel["LUT"].guardband_percent
        ),
        "",
        "Routed kernel estimate",
        format_resource_table(result.kernel, result.budget_fraction),
    ]
    if result.full_bitstream is not None:
        lines.extend(
            [
                "",
                "U55C full-bitstream estimate (platform shell included)",
                format_resource_table(result.full_bitstream, None),
            ]
        )
    if result.warnings:
        lines.append("")
        lines.append("Model warnings")
        lines.extend("- " + warning for warning in result.warnings)
    return "\n".join(lines) + "\n"


def add_config_override_args(parser: argparse.ArgumentParser) -> None:
    for key, flag in CONFIG_FLAGS.items():
        if key not in FIXED_BURSTS:
            parser.add_argument("--" + flag, dest=key, type=int)


def platform_from_args(args: argparse.Namespace) -> Optional[Platform]:
    if args.platform == "none":
        return None
    if args.platform != "custom":
        return PLATFORMS[args.platform]
    capacities = {
        "LUT": args.capacity_lut,
        "FF": args.capacity_ff,
        "BRAM36": args.capacity_bram36,
        "URAM288": args.capacity_uram288,
        "DSP": args.capacity_dsp,
    }
    missing = [name for name, value in capacities.items() if value is None]
    if missing:
        raise ValueError(
            "custom platform requires capacities for: %s" % ", ".join(missing)
        )
    if any(float(value) <= 0 for value in capacities.values()):
        raise ValueError("custom platform capacities must be positive")
    return Platform(
        key="custom",
        name=args.platform_name,
        scenario="custom",
        lut=float(args.capacity_lut),
        ff=float(args.capacity_ff),
        bram36=float(args.capacity_bram36),
        uram288=float(args.capacity_uram288),
        dsp=float(args.capacity_dsp),
        dram_bw_gbps=(
            float(args.dram_bw_gbps) if args.dram_bw_gbps is not None else None
        ),
    )


def parse_args(argv: Optional[Sequence[str]] = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mode", choices=("plain", "dictionary"))
    parser.add_argument("--lz-sets", help="(engines per set, number of sets), e.g. (2,4)")
    parser.add_argument(
        "--config",
        type=Path,
        default=DEFAULT_CONFIG_PATH,
        help="zstd_config.hpp used as input defaults (default: %(default)s)",
    )
    parser.add_argument(
        "--platform",
        choices=("none", "custom", *PLATFORMS.keys()),
        default="u55c",
        help="capacity preset (default: %(default)s)",
    )
    parser.add_argument("--platform-name", default="Custom FPGA")
    parser.add_argument("--capacity-lut", type=float)
    parser.add_argument("--capacity-ff", type=float)
    parser.add_argument(
        "--capacity-bram36",
        type=float,
        help="custom BRAM capacity in BRAM36-equivalent tiles",
    )
    parser.add_argument(
        "--capacity-uram288",
        type=float,
        help="custom URAM capacity in URAM288 blocks",
    )
    parser.add_argument("--capacity-dsp", type=float)
    parser.add_argument("--dram-bw-gbps", type=float)
    parser.add_argument(
        "--budget-fraction",
        type=float,
        default=0.25,
        help="fraction of total platform resources available to the kernel (default: 0.25)",
    )
    parser.add_argument(
        "--guardband-percent",
        type=float,
        default=0.0,
        help="optional margin for all resources and budget checks; default 0 uses raw predictions",
    )
    parser.add_argument("--json", action="store_true", help="emit machine-readable JSON")
    parser.add_argument(
        "--validate-results",
        nargs="+",
        type=Path,
        help="validate the model against one or more extract_pnr_calibration CSVs",
    )
    parser.add_argument("--list-platforms", action="store_true")
    add_config_override_args(parser)
    return parser.parse_args(argv)


def main(argv: Optional[Sequence[str]] = None) -> int:
    args = parse_args(argv)
    try:
        if args.list_platforms:
            for key, platform in PLATFORMS.items():
                print(
                    "%s: %s | LUT=%s FF=%s BRAM36=%s URAM288=%s DSP=%s DRAM_BW=%sGB/s"
                    % (
                        key,
                        platform.name,
                        number(platform.lut),
                        number(platform.ff),
                        number(platform.bram36),
                        number(platform.uram288),
                        number(platform.dsp),
                        number(platform.dram_bw_gbps),
                    )
                )
            return 0
        if args.validate_results:
            return validate_csvs(args.validate_results)
        if not args.mode or not args.lz_sets:
            raise ValueError("--mode and --lz-sets are required for prediction")
        if not args.config.is_file():
            raise ValueError("configuration file not found: %s" % args.config)
        config = read_config(args.config)
        override_names = []
        for key in CONFIG_KEYS:
            value = getattr(args, key, None)
            if value is not None:
                config[key] = value
                override_names.append(key)
        config = fixed_burst_config(config)
        layout = parse_lz_sets(args.lz_sets)
        platform = platform_from_args(args)
        result = estimate(
            mode=args.mode,
            layout=layout,
            config=config,
            platform=platform,
            budget_fraction=args.budget_fraction,
            guardband_percent=args.guardband_percent,
        )
        config_source = str(args.config.resolve())
        if override_names:
            config_source += " + CLI overrides: " + ", ".join(override_names)
        config_source += " + fixed burst policy 32/32/64/8/16"
        print(estimate_to_json(result) if args.json else format_estimate(result, config_source))
        return 0
    except (OSError, ValueError) as error:
        print("error: %s" % error, file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
