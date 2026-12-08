"""Read SpaceZ build reports and format benchmark results in Markdown."""

import json
import math
import re


APPLICATIONS = (
    ("01-cloudflare-dict", "Cloudflare"),
    ("02-rocksdb", "RocksDB"),
    ("03-zfs", "ZFS"),
    ("04-zram", "zram"),
)
ABLATION = (
    ("05-baseline", "Baseline"),
    ("06-epoch", "+ Epoch-based reset avoidance"),
    ("07-two-byte", "+ Two-byte processing"),
    ("04-zram", "+ Engine sharing (4:1)"),
)


def _routed_resources(path):
    columns = ()
    rows = []
    with path.open() as report:
        for line in report:
            if not line.startswith("|"):
                continue
            cells = [cell.strip() for cell in line.strip().strip("|").split("|")]
            if cells[0] == "Instance" and "Total LUTs" in cells:
                columns = cells
            elif cells[0] == "zstd_comp_1" and len(cells) == len(columns):
                rows.append(dict(zip(columns, cells)))
    if len(rows) != 1:
        raise ValueError(f"{path}: expected one inclusive zstd_comp_1 row, found {len(rows)}")
    names = {"lut": "Total LUTs", "ff": "FFs", "dsp": "DSP Blocks",
             "ramb36": "RAMB36", "ramb18": "RAMB18", "uram": "URAM"}
    try:
        return {name: int(rows[0][column].replace(",", "")) for name, column in names.items()}
    except (KeyError, ValueError) as error:
        raise ValueError(f"{path}: invalid zstd_comp_1 resource row ({error})") from error


def _achieved_clock(path):
    clock = None
    rates = []
    for line in path.read_text().splitlines():
        field, _, value = line.strip().partition(":")
        if field == "Name":
            clock = value.strip()
        elif field == "Achieved Freq" and clock == "ulp_ucs_aclk_kernel_00":
            match = re.fullmatch(r"\s*(\d+(?:\.\d+)?)\s*MHz\s*", value)
            if match:
                rates.append(float(match.group(1)))
    if len(rates) != 1 or rates[0] <= 0:
        raise ValueError(f"{path}: expected one achieved frequency for ulp_ucs_aclk_kernel_00")
    return rates[0]


def read_build_facts(folder):
    """Read the actual layout, CU-inclusive primitive counts, and U55C user clock."""
    manifest = folder / "build.json"
    command = json.loads(manifest.read_text())["command"]
    layouts = [arg.split("=", 1)[1] for arg in command if arg.startswith("LZ_SETS=")]
    if len(layouts) != 1 or not re.fullmatch(r"\([1-9]\d*,[1-9]\d*\)", layouts[0]):
        raise ValueError(f"{manifest}: expected one LZ_SETS=(n,k) argument")
    return {"layout": layouts[0], "clock_mhz": _achieved_clock(folder / "xclbin_info.txt"),
            **_routed_resources(folder / "hierarchy_routed.rpt")}


def _sig(value, digits=3):
    """Significant figures without scientific notation."""
    if not math.isfinite(value) or value < 0:
        raise ValueError(f"Invalid result: {value}")
    if value == 0:
        return "0"
    places = digits - 1 - math.floor(math.log10(value))
    return f"{round(value, places):,.{max(0, places)}f}"


def _table(headers, rows):
    def line(row):
        return "| " + " | ".join(row) + " |"

    return "\n".join([line(headers), line(["---"] + ["---:"] * (len(headers) - 1)),
                       *(line(row) for row in rows)])


def render_tables(results):
    """Format case summaries with throughput_mbps and corpus-wide compression_ratio."""
    timing = "SpaceZ throughput is from one verified run without warmup."
    app_rows = []
    for key, label in APPLICATIONS:
        row = results[key]
        bram_mib = (36 * row["ramb36"] + 18 * row["ramb18"]) / 1024
        uram_mib = 288 * row["uram"] / 1024
        bw = row.get("external_bw_gbps")
        app_rows.append([label, row["layout"], _sig(row["throughput_mbps"]),
                         _sig(row["clock_mhz"]), _sig(row["lut"] / 1000),
                         _sig(row["ff"] / 1000), str(row["dsp"]), _sig(bram_mib),
                         _sig(uram_mib), _sig(bw) if bw is not None else "—"])

    baseline = results["05-baseline"]["throughput_mbps"]
    ablation_rows = []
    for key, label in ABLATION:
        rate = results[key]["throughput_mbps"]
        ablation_rows.append([label, _sig(rate), _sig(rate / baseline, 2) + "×"])

    zfs_l1 = results["08-zfs-l1"]
    return "\n\n".join([
        "### Application Benchmarks",
        _table(["Application", "LZ_SETS", "Throughput (MB/s)", "Clock (MHz)", "LUT (K)",
                "FF (K)", "DSP", "BRAM (Mib)", "URAM (Mib)", "Ext. BW (GB/s)"], app_rows),
        timing + " Ext. BW uses the upper traffic estimate reconstructed by the host, divided by device-event time.",
        "### Ablation Study",
        _table(["Configuration", "Throughput (MB/s)", "Speedup vs. baseline"], ablation_rows),
        "### ZFS Level 1 Benchmark",
        _table(["Design", "Throughput (MB/s)", "Compression ratio (×)"],
               [["SpaceZ", _sig(zfs_l1["throughput_mbps"]), _sig(zfs_l1["compression_ratio"])]]),
    ]) + "\n"
