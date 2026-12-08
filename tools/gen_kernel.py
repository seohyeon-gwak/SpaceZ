#!/usr/bin/env python3
import argparse
import json
import os
import re
import shlex
import subprocess

if __package__:
    from .models.lz_layout import format_lz_sets, parse_lz_sets
else:
    from models.lz_layout import format_lz_sets, parse_lz_sets

PARAM_SEP = ",\n    "


OUTPUT_BURST_CONFIG = {
    "LIT_HEADER_BURST_BEATS": "ZSTD_CFG_LIT_HEADER_BURST_BEATS",
    "LIT_ENC_BURST_BEATS": "ZSTD_CFG_LIT_ENC_BURST_BEATS",
    "RAW_LITERAL_BURST_BEATS": "ZSTD_CFG_RAW_LITERAL_BURST_BEATS",
    "SEQ_HEADER_BURST_BEATS": "ZSTD_CFG_SEQ_HEADER_BURST_BEATS",
    "SEQ_PAYLOAD_BURST_BEATS": "ZSTD_CFG_SEQ_PAYLOAD_BURST_BEATS",
}


RESOURCE_OVERRIDES = {
    "ZSTD_CFG_" + key for key in (
        "WINDOW_LOG", "BLOCK_LOG", "MAX_FILE_LOG", "DICT_CAPACITY_LOG",
        "CHAIN_LOG", "HASH_TABLE_LOG", "SRC_SHORT_HASH_LOG",
        "SRC_LONG_HASH_LOG", "EPOCH_MAX",
    )
} | set(OUTPUT_BURST_CONFIG.values())


def validate_resource_defines(defines):
    seen = set()
    for token in shlex.split(defines):
        match = re.fullmatch(r"-D([A-Za-z_]\w*)=(0|[1-9][0-9]*)", token)
        if not match or match[1] not in RESOURCE_OVERRIDES:
            raise ValueError(f"unsupported RESOURCE_CFG_DEFINES entry: {token}")
        if match[1] in seen:
            raise ValueError(f"duplicate configuration override: {match[1]}")
        seen.add(match[1])


def read_burst_beats(src_dir, resource_cfg_defines=""):
    types_path = os.path.join(src_dir, "zstd_types.hpp")
    config_path = os.path.join(src_dir, "zstd_config.hpp")
    beats = {}
    with open(types_path) as f:
        for line in f:
            m = re.match(r"\s*#define\s+(\w*BURST_BEATS)\s+(\d+)", line)
            if m:
                beats[m.group(1)] = int(m.group(2))

    config_values = {}
    with open(config_path) as f:
        for line in f:
            match = re.match(r"\s*#define\s+(ZSTD_CFG_\w*BURST_BEATS)\s+(\d+)", line)
            if match:
                config_values[match.group(1)] = int(match.group(2))
    for token in shlex.split(resource_cfg_defines):
        match = re.fullmatch(r"-D([A-Za-z_]\w*)=(\d+)", token)
        if match and match.group(1) in OUTPUT_BURST_CONFIG.values():
            config_values[match.group(1)] = int(match.group(2))
    for public_name, config_name in OUTPUT_BURST_CONFIG.items():
        if config_name in config_values:
            beats[public_name] = config_values[config_name]

    needed = {b for _, _, b in CONSUMER_STREAMS} | {
        "SRC_READ_BURST_BEATS",
        "RAW_LITERAL_BURST_BEATS",
    }
    missing = needed - set(beats)
    if missing:
        raise SystemExit(
            f"{types_path}/{config_path}: could not resolve "
            f"{' '.join(sorted(missing))}"
        )
    for name in needed:
        value = beats[name]
        if value < 1 or value > 256 or value & (value - 1):
            raise SystemExit(
                f"{name}={value} must be a power of two in [1, 256] "
                "(writer padding and AXI burst limit)"
            )
    return beats


def write_if_changed(path, content):
    if os.path.exists(path):
        with open(path, "r") as f:
            if f.read() == content:
                return False
    with open(path, "w") as f:
        f.write(content)
    return True


class Layout:
    def __init__(self, sets):
        self.sets = list(sets)
        self.nsets = len(sets)
        self.total = sum(sets)
        self.max_set = max(sets)
        self.cfg = format_lz_sets(sets)
        self.set_of = []
        self.local_of = []
        for s, n in enumerate(sets):
            for i in range(n):
                self.set_of.append(s)
                self.local_of.append(i)
        self.base = []
        acc = 0
        for n in sets:
            self.base.append(acc)
            acc += n

    @property
    def multi_set(self):
        return self.nsets > 1

    def sfx(self, s):
        return "_s{}".format(s) if self.multi_set else ""

    def engines(self, s):
        return range(self.base[s], self.base[s] + self.sets[s])


def gen_layout(L):
    sizes = ", ".join(str(n) for n in L.sets)
    return f"""#pragma once

#define ZSTD_MULTI_ENGINE 1
#define LZ_NSETS {L.nsets}
#define LZ_TOTAL_ENGINES {L.total}
#define LZ_MAX_SET_SIZE {L.max_set}

constexpr int LZ_SET_SIZES[LZ_NSETS] = {{{sizes}}};
"""


def memory_banks(metadata):
    hardware = metadata["hardwarePlatforms"]
    partitions = hardware.get("reconfigurablePartitions")
    if partitions:
        rp_id = metadata.get("defaultRPId")
        if rp_id is None and len(partitions) == 1:
            hardware = partitions[0]
        else:
            matches = [p for p in partitions if str(p["id"]) == str(rp_id)]
            if len(matches) != 1:
                raise ValueError("cannot identify the default reconfigurable partition")
            hardware = matches[0]

    banks = {"HBM": set(), "DDR": set()}
    for bus in hardware["hardwarePlatform"]["busInterfaces"]:
        tag = bus.get("spTag")
        if tag not in banks:
            continue
        for segment in bus.get("addressSegments", []):
            index = str(segment["index"])
            if not index.isdecimal():
                raise ValueError(f"invalid {tag} bank index: {index}")
            banks[tag].add(int(index))

    for kind in ("HBM", "DDR"):
        if banks[kind]:
            return kind, sorted(banks[kind])
    raise ValueError("no HBM or DDR address segments found")


def platform_memory(platform):
    try:
        result = subprocess.run(
            ["platforminfo", "--json", "-p", platform],
            capture_output=True, text=True, timeout=60, check=True,
        )
    except FileNotFoundError as exc:
        raise ValueError("platforminfo not found. Source the Vitis settings script first.") from exc
    except subprocess.CalledProcessError as exc:
        reason = exc.stderr.strip() or exc.stdout.strip() or f"exit {exc.returncode}"
        raise ValueError(f"platforminfo failed for {platform}: {reason}") from exc
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise ValueError(f"cannot query {platform}: {exc}") from exc
    try:
        return memory_banks(json.loads(result.stdout))
    except (KeyError, TypeError, AttributeError, ValueError) as exc:
        raise ValueError(f"invalid platforminfo memory data for {platform}: {exc}") from exc


def gen_connectivity(L, mode, platform):
    kind, banks = platform_memory(platform)
    print(f"[gen_kernel] {platform}: {len(banks)} {kind} banks")
    return render_connectivity(L, mode, kind, banks)


def render_connectivity(L, mode, kind, banks):
    count = len(banks)
    if kind == "HBM":
        # Keep the U55C port order and even-numbered channels.
        stride = 2 if count >= 17 else 1
        src, meta, table, *enc, raw, seq = [i * stride % count for i in range(9)]
        input_aux = meta
    else:
        src = input_aux = 0
        if count >= 4:
            meta, encoded, raw = 1, 2, 3
        elif count == 3:
            meta, encoded, raw = 0, 1, 2
        else:
            meta, encoded, raw = 0, count - 1, count - 1
        table, enc, seq = meta, [encoded] * 4, raw

    lines = ["[connectivity]"]

    def sp(port, slot):
        lines.append(f"sp=zstd_comp_1.{port}:{kind}[{banks[slot]}]")

    dictionary = mode == "dictionary"
    input_port = "dict_hash_and_src" if dictionary else "src"
    for s in range(L.nsets):
        sp(input_port + L.sfx(s), src)
    if dictionary:
        sp("dict_content", input_aux)
    sp("src_sizes", input_aux)
    sp("out_lit_table", table)
    for k, slot in enumerate(enc, 1):
        sp(f"out_enc{k}", slot)
    for s in range(L.nsets):
        sp(f"out_raw{L.sfx(s)}", raw)
    sp("out_seq_header", meta)
    sp("out_seq", seq)
    sp("out_meta", meta)
    return "\n".join(lines) + "\n"


OUT_ROLES = [
    (
        "out_lit_table",
        "OutputAxiWord",
        "LIT_HEADER_BURST_BEATS",
        "LIT_HEADER_STRIDE_BYTES",
        "OUTPUT_AXI_BITS",
    ),
    (
        "out_enc1",
        "OutputAxiWord",
        "LIT_ENC_BURST_BEATS",
        "LIT_ENCODED_STRIDE_BYTES",
        "OUTPUT_AXI_BITS",
    ),
    (
        "out_enc2",
        "OutputAxiWord",
        "LIT_ENC_BURST_BEATS",
        "LIT_ENCODED_STRIDE_BYTES",
        "OUTPUT_AXI_BITS",
    ),
    (
        "out_enc3",
        "OutputAxiWord",
        "LIT_ENC_BURST_BEATS",
        "LIT_ENCODED_STRIDE_BYTES",
        "OUTPUT_AXI_BITS",
    ),
    (
        "out_enc4",
        "OutputAxiWord",
        "LIT_ENC_BURST_BEATS",
        "LIT_ENCODED_STRIDE_BYTES",
        "OUTPUT_AXI_BITS",
    ),
    (
        "out_seq_header",
        "OutputAxiWord",
        "SEQ_HEADER_BURST_BEATS",
        "SEQ_HEADER_STRIDE_BYTES",
        "OUTPUT_AXI_BITS",
    ),
    (
        "out_seq",
        "SeqOutputAxiWord",
        "SEQ_PAYLOAD_BURST_BEATS",
        "SEQ_PAYLOAD_STRIDE_BYTES",
        "SEQ_OUTPUT_AXI_BITS",
    ),
]

CONSUMER_STREAMS = [
    ("lit_table_words", "OUTPUT_AXI_BITS", "LIT_HEADER_BURST_BEATS"),
    ("enc1_words", "OUTPUT_AXI_BITS", "LIT_ENC_BURST_BEATS"),
    ("enc2_words", "OUTPUT_AXI_BITS", "LIT_ENC_BURST_BEATS"),
    ("enc3_words", "OUTPUT_AXI_BITS", "LIT_ENC_BURST_BEATS"),
    ("enc4_words", "OUTPUT_AXI_BITS", "LIT_ENC_BURST_BEATS"),
    ("seq_header_words", "OUTPUT_AXI_BITS", "SEQ_HEADER_BURST_BEATS"),
    ("seq_words", "SEQ_OUTPUT_AXI_BITS", "SEQ_PAYLOAD_BURST_BEATS"),
]


def kernel_params(L, dictionary, overlap_roles):
    params = []
    if dictionary:
        params.append("const DictHashTableWord *dict_content")
        for s in range(L.nsets):
            params.append(
                f"hls::burst_maxi<DictHashTableWord> " f"dict_hash_and_src{L.sfx(s)}"
            )
        params += [
            "const ap_uint<32> dict_size",
            "const off_type dict_rep1",
            "const off_type dict_rep2",
            "const off_type dict_rep3",
        ]
    else:
        for s in range(L.nsets):
            params.append(f"hls::burst_maxi<DictHashTableWord> src{L.sfx(s)}")
    params += [
        "const ap_uint<32> *src_sizes",
        "const ap_uint<32> num_files",
        "const ap_uint<32> dictionary_id",
        "const ap_uint<64> file_distribution",
    ]
    for s in range(L.nsets):
        params.append(f"const ap_uint<32> total_block_num{L.sfx(s)}")
    params.append("const ap_uint<32> total_src_size")
    for g in range(L.total):
        params.append(f"const ap_uint<32> block_count{g}")
    if L.multi_set:
        for s in range(L.nsets):
            params.append(f"const ap_uint<32> set_base_block{L.sfx(s)}")
    for role, ctype, _, _, _ in OUT_ROLES[:5]:
        params.append(f"hls::burst_maxi<ap_uint<512>> {role}" if role in overlap_roles
                      else f"{ctype} *{role}")
    for s in range(L.nsets):
        params.append(f"OutputAxiWord *out_raw{L.sfx(s)}")
    for role, ctype, _, _, _ in OUT_ROLES[5:]:
        params.append(f"hls::burst_maxi<ap_uint<512>> {role}" if role in overlap_roles
                      else f"{ctype} *{role}")
    params.append("AssemblyPlan *out_meta")
    return params


def out_port_order(L):
    return (
        [r[0] for r in OUT_ROLES[:5]]
        + [f"out_raw{L.sfx(s)}" for s in range(L.nsets)]
        + [r[0] for r in OUT_ROLES[5:]]
        + ["out_meta"]
    )


def iface_lines(L, dictionary, overlap_roles):
    burst = {}
    for role, _, beats, _, _ in OUT_ROLES:
        burst[role] = beats
    for s in range(L.nsets):
        burst[f"out_raw{L.sfx(s)}"] = "RAW_LITERAL_BURST_BEATS"

    order = []
    if dictionary:
        order.append("dict_content")
        order += [f"dict_hash_and_src{L.sfx(s)}" for s in range(L.nsets)]
    else:
        order += [f"src{L.sfx(s)}" for s in range(L.nsets)]
    order.append("src_sizes")
    order += out_port_order(L)

    lines = []
    source_ports = set(
        [f"dict_hash_and_src{L.sfx(s)}" for s in range(L.nsets)]
        if dictionary
        else [f"src{L.sfx(s)}" for s in range(L.nsets)]
    )
    for b, p in enumerate(order):
        bundle = f"gmem{b}"
        if p in overlap_roles:
            max_write_burst = 8 if p in ("out_enc1", "out_seq_header") else 16
            lines.append(f"#pragma HLS INTERFACE m_axi port = {p} bundle = {bundle} "
                         f"max_write_burst_length = {max_write_burst} num_write_outstanding = 2 latency = 1")
        elif p in burst:
            lines.append(f"  M_AXI_WRITE_BURST({p}, {bundle}, {burst[p]})")
        elif p in source_ports:
            lines.append(f"  M_AXI_READ_BURST({p}, {bundle}, SRC_READ_BURST_BEATS)")
        elif p == "src_sizes":
            lines.append(
                f"#pragma HLS INTERFACE m_axi port = {p} bundle = {bundle} "
                "num_read_outstanding = 4"
            )
        else:
            lines.append(f"#pragma HLS INTERFACE m_axi port = {p} bundle = {bundle}")
    return "\n".join(lines)


def set_decls(L, s, beats):
    x = L.sfx(s)
    n = L.sets[s]
    route_depth = 2 * n + 2
    counts = ", ".join(f"block_count{g}" for g in L.engines(s))
    src_fifo_depth = 2 * beats["SRC_READ_BURST_BEATS"]
    out = [
        f"  const ap_uint<32> block_count{x}[{n}] = {{{counts}}};",
        f"  hls::stream<SrcReadInfo> src_info{x}[{n}];",
        f"#pragma HLS STREAM variable = src_info{x} depth = 4",
        f"  hls::stream<SrcBurstToken> src_burst_tokens{x}[{n}];",
        f"#pragma HLS STREAM variable = src_burst_tokens{x} depth = 2",
        f"  hls::stream<DictHashTableWord> src_words{x}[{n}];",
        f"#pragma HLS STREAM variable = src_words{x} depth = {src_fifo_depth}",
        f"  hls::stream_of_blocks<literal_counts_t> literal_counts_block{x}[{n}];",
        f"#pragma HLS bind_storage variable = literal_counts_block{x} type = RAM_S2P impl = bram latency = 1",
        f"  hls::stream_of_blocks<literal_counts_t> literal_counts_block1{x}[{n}];",
        f"#pragma HLS bind_storage variable = literal_counts_block1{x} type = RAM_S2P impl = bram latency = 1",
        f"  hls::stream_of_blocks<literal_buffer_t> literal_block{x}[{n}];",
        f"#pragma HLS bind_storage variable = literal_block{x} type = RAM_1WNR impl = uram",
        f"  hls::stream<LitBlockContext> literal_context{x}[{n}];",
        f"  hls::stream_of_blocks<ll_counts_t> ll_counts_block{x}[{n}];",
        f"  hls::stream<CountBlockContext<MaxLL>> ll_count_context{x}[{n}];",
        f"  hls::stream_of_blocks<off_counts_t> off_counts_block{x}[{n}];",
        f"  hls::stream<CountBlockContext<MaxOff>> off_count_context{x}[{n}];",
        f"  hls::stream_of_blocks<ml_counts_t> ml_counts_block{x}[{n}];",
        f"  hls::stream<CountBlockContext<MaxML>> ml_count_context{x}[{n}];",
        f"  hls::stream_of_blocks<sequence_buffer_t> sequence_block{x}[{n}];",
        f"#pragma HLS bind_storage variable = sequence_block{x} type = RAM_2P impl = uram",
        f"  hls::stream<ap_uint<SEQ_COUNT_WIDTH>> sequence_buffer_count{x}[{n}];",
        "",
        f"  hls::stream<BlockTask> ready{x}[{n}];",
        f"#pragma HLS STREAM variable = ready{x} depth = 4",
        f"  hls::stream<prod_id_t> route_ll{x};",
        f"  hls::stream<prod_id_t> route_off{x};",
        f"  hls::stream<prod_id_t> route_ml{x};",
        f"  hls::stream<prod_id_t> route_lit{x};",
        f"  hls::stream<prod_id_t> route_seq{x};",
        f"  hls::stream<BlockTask> task_out{x};",
    ]
    for nm in (
        "route_ll",
        "route_off",
        "route_ml",
        "route_lit",
        "route_seq",
        "task_out",
    ):
        out.append(f"#pragma HLS STREAM variable = {nm}{x} depth = {route_depth}")
    return "\n".join(out)


def writer_streams_decl(L, beats):
    out = [
    ]
    for name, bits, beat_macro in CONSUMER_STREAMS:
        depth = 2 * beats[beat_macro]
        out += [
            f"  hls::stream<OutWordPack<{bits}>> {name}[{L.nsets}];",
            f"#pragma HLS STREAM variable = {name} depth = {depth}",
        ]
    for name, patch_type in [("table_patch", "TablePrefixPatch"),
                             ("encoded_patch", "EncodedPrefixPatch"),
                             ("raw_patch", "RawPrefixPatch"),
                             ("sequence_patch", "SequencePrefixPatch")]:
        out += [f"  hls::stream<{patch_type}> {name}[{L.nsets}];",
                f"#pragma HLS STREAM variable = {name} depth = 4"]
    if L.multi_set:
        out += [
            f"  hls::stream<MetaSlot> meta_slots[{L.nsets}];",
            "#pragma HLS STREAM variable = meta_slots depth = 4",
        ]
    out += [
        "",
    ]
    raw_depth = 2 * beats["RAW_LITERAL_BURST_BEATS"]
    for s in range(L.nsets):
        x = L.sfx(s)
        n = L.sets[s]
        out += [
            f"  hls::stream<OutWordPack<OUTPUT_AXI_BITS>> raw_words{x}[{n}];",
            f"#pragma HLS STREAM variable = raw_words{x} depth = {raw_depth}",
            f"  hls::stream<BlockTask> raw_tasks{x}[{n}];",
            f"#pragma HLS STREAM variable = raw_tasks{x} depth = 4",
        ]
    return "\n".join(out)


def writer_arrays_decl(L):

    def one(tag, engines_of=None):
        if engines_of is not None:
            vals = [f"block_count{g}" for g in engines_of]
            bases = [
                (f"set_base_block{L.sfx(L.set_of[g])}" if L.multi_set else "0")
                for g in engines_of
            ]
        else:
            vals = [f"total_block_num{L.sfx(s)}" for s in range(L.nsets)]
            bases = [
                (f"set_base_block{L.sfx(s)}" if L.multi_set else "0")
                for s in range(L.nsets)
            ]
        n = len(vals)
        return (
            f"  const ap_uint<32> blk_{tag}[{n}] = {{\n"
            f"      {', '.join(vals)}}};\n"
            f"  const ap_uint<32> base_{tag}[{n}] = {{\n"
            f"      {', '.join(bases)}}};"
        )

    out = []
    if L.multi_set:
        out += [one(role[len("out_") :]) for role, _, _, _, _ in OUT_ROLES]
    for s in range(L.nsets):
        out.append(one(f"raw{L.sfx(s)}", engines_of=L.engines(s)))
    if L.multi_set:
        out.append(one("meta"))
    return "\n".join(out)


def writer_calls(L, overlap_roles):
    stream_of = dict((r[0], c[0]) for r, c in zip(OUT_ROLES, CONSUMER_STREAMS))
    prefixed = {"out_lit_table": ("table_patch", "TABLE_PREFIX"),
                "out_enc1": ("encoded_patch", "ENCODED_PREFIX"),
                "out_seq_header": ("sequence_patch", "SEQUENCE_PREFIX")}
    out = []
    for role, _, beat_macro, stride_macro, bits in OUT_ROLES:
        tag = role[len("out_"):]
        stream = stream_of[role]
        if role in prefixed:
            patch, prefix = prefixed[role]
            writer = "table_prefixed_axi_writer_overlap" if role in overlap_roles else "prefixed_axi_writer"
            if L.multi_set:
                out.append(f"  {writer}<{bits}, {beat_macro}, {stride_macro},\n"
                           f"      frame_assembly::{prefix}, {L.nsets}>(\n"
                           f"      blk_{tag}, base_{tag}, {stream}, {patch}, {role});")
            else:
                out.append(f"  {writer}_single<{bits}, {beat_macro}, {stride_macro},\n"
                           f"      frame_assembly::{prefix}>(total_block_num, {stream}[0], {patch}[0], {role});")
        elif L.multi_set:
            out.append(f"  axi_word_writer_multi<{bits}, {beat_macro}, {stride_macro}, {L.nsets}>(\n"
                       f"      blk_{tag}, base_{tag}, {stream}, {role});")
        else:
            out.append(f"  axi_word_writer<{bits}, {beat_macro}, {stride_macro}>(\n"
                       f"      total_block_num, {stream}[0], {role});")
    for s in range(L.nsets):
        x = L.sfx(s)
        out.append(f"  raw_axi_word_writer_multi<{L.sets[s]}>(\n"
                   f"      blk_raw{x}, base_raw{x}, raw_tasks{x}, raw_words{x}, raw_patch[{s}], out_raw{x});")
    if L.multi_set:
        out.append(f"  meta_axi_writer_multi<{L.nsets}>(blk_meta, base_meta, meta_slots, out_meta);")
    return "\n".join(out)


def producer_calls(L, s, dictionary):
    x = L.sfx(s)
    calls = []
    for i, g in enumerate(L.engines(s)):
        if dictionary:
            head = (
                f"      dict_size, dict_rep1, dict_rep2, dict_rep3,\n"
                f"      dict_window_p[{g}],\n"
                f"#if ZSTD_HASH8_ENABLED\n"
                f"      long_dict_request[{g}],\n"
                f"#endif\n"
                f"#if ZSTD_HASH4_ENABLED\n"
                f"      dict_request[{g}],\n"
                f"#endif\n"
                f"#if ZSTD_HASH8_ENABLED\n"
                f"      long_dict_hit[{g}],\n"
                f"#endif\n"
                f"#if ZSTD_HASH4_ENABLED\n"
                f"      dict_hit[{g}],\n"
                f"#endif"
            )
            head = (f"#if ZSTD_LZ77_2X\n"
                    f"      dict_size, dict_rep1, dict_rep2, dict_rep3, dict_window_p[{g}],\n"
                    f"#if ZSTD_HASH8_ENABLED\n      long_dict_table_word_stream[{g}],\n#endif\n"
                    f"#if ZSTD_HASH4_ENABLED\n      dict_table_word_stream[{g}],\n#endif\n"
                    f"#else\n{head}\n#endif")
        else:
            head = ""
        calls.append(
            f"  lz77_producer<{g}>(\n"
            f"{head}\n"
            f"      file_count{g},\n"
            f"      src_info{x}[{i}], src_words{x}[{i}], "
            f"src_burst_tokens{x}[{i}], src_size,\n"
            f"      block_count{x}[{i}], fi_to_p[{g}], "
            f"literal_counts_block{x}[{i}],\n"
            f"      literal_counts_block1{x}[{i}],\n"
            f"      literal_block{x}[{i}], literal_context{x}[{i}], "
            f"ll_counts_block{x}[{i}],\n"
            f"      ll_count_context{x}[{i}], off_counts_block{x}[{i}], "
            f"off_count_context{x}[{i}],\n"
            f"      ml_counts_block{x}[{i}], ml_count_context{x}[{i}], "
            f"sequence_block{x}[{i}],\n"
            f"      sequence_buffer_count{x}[{i}], ready{x}[{i}],\n"
            f"      raw_words{x}[{i}], raw_tasks{x}[{i}]);"
        )
    return "\n".join(calls)


def file_count_decls(L):
    out = [
        "  const ap_uint<32> files_per_engine =",
        "      file_distribution.range(31, 0);",
        "  const ap_uint<32> extra_file_engines =",
        "      file_distribution.range(63, 32);",
    ]
    for g in range(L.total):
        out += [
            f"  const ap_uint<32> file_count{g} =",
            f"      files_per_engine + (extra_file_engines > {g});",
        ]
    return "\n".join(out)


def source_reader_calls(L, dictionary):
    calls = []
    for s in range(L.nsets):
        x = L.sfx(s)
        n = L.sets[s]
        if dictionary and s == 0:
            calls.append(
                f"  read_dict_hash_tables_and_src_set<"
                f"{s}, {n}, SRC_READ_BURST_BEATS>(\n"
                f"      dict_hash_and_src{x}, dict_size, src_info{x},\n"
                f"#if ZSTD_HASH8_ENABLED\n"
                f"      long_dict_table_word_stream,\n"
                f"#endif\n"
                f"#if ZSTD_HASH4_ENABLED\n"
                f"      dict_table_word_stream,\n"
                f"#endif\n"
                f"      src_burst_tokens{x}, src_words{x});"
            )
        else:
            port = f"dict_hash_and_src{x}" if dictionary else f"src{x}"
            base = "DICT_HASH_TABLE_PREFIX_WORDS" if dictionary else "0"
            calls.append(
                f"  read_src_set<{s}, {n}, SRC_READ_BURST_BEATS>(\n"
                f"      {port}, {base}, src_info{x}, "
                f"src_burst_tokens{x}, src_words{x});"
            )
    return "\n".join(calls)


def pair_lookup_calls(L):
    calls = []
    for pair in range((L.total + 1) // 2):
        lane0 = 2 * pair
        lane1 = lane0 + 1
        has_second = "true" if lane1 < L.total else "false"
        calls.append(
            f"#if ZSTD_HASH8_ENABLED\n"
            f"  dictionary_lookup_pair<0, {pair}, {has_second}, "
            f"HASH_TABLE_LOG,\n"
            f"                         DICT_LONG_HASH_TABLE_SIZE,\n"
            f"                         LONG_DICT_HASH_PARTITION_FACTOR>(\n"
            f"      long_dict_table_word_stream[{pair}], dict_size,\n"
            f"      long_dict_request[{lane0}], "
            f"long_dict_request[{lane1}],\n"
            f"      long_dict_hit[{lane0}], long_dict_hit[{lane1}]);\n"
            f"#endif\n"
            f"#if ZSTD_HASH4_ENABLED\n"
            f"  dictionary_lookup_pair<1, {pair}, {has_second}, "
            f"CHAIN_LOG,\n"
            f"                         DICT_HASH_TABLE_SIZE,\n"
            f"                         SHORT_DICT_HASH_PARTITION_FACTOR>(\n"
            f"      dict_table_word_stream[{pair}], dict_size,\n"
            f"      dict_request[{lane0}], dict_request[{lane1}],\n"
            f"      dict_hit[{lane0}], dict_hit[{lane1}]);\n"
            f"#endif"
        )
    return "\n".join(calls)


def dict_suffix_names(L, s):
    if not L.multi_set:
        return (
            "dict_huf_word_stream",
            "dict_of_fse_word_stream",
            "dict_ml_fse_word_stream",
            "dict_ll_fse_word_stream",
            "dict_fse_state_word_stream",
        )
    return (
        f"dict_huf_fan[{s}]",
        f"dict_of_fse_fan[{s}]",
        f"dict_ml_fse_fan[{s}]",
        f"dict_ll_fse_fan[{s}]",
        f"dict_fse_state_fan[{s}]",
    )


def consumer_calls(L, s):
    x = L.sfx(s)
    n = L.sets[s]
    meta_out = f"meta_slots[{s}]" if L.multi_set else "out_meta"
    huf, of, ml, ll, state = dict_suffix_names(L, s)
    dict_args = (
        f"                   {huf}, {of},\n"
        f"                   {ml}, {ll},\n"
        f"                   {state},"
    )
    return (
        f"  route_dispatch<{n}>(total_block_num{x}, ready{x}, route_ll{x}, "
        f"route_off{x},\n"
        f"                  route_ml{x}, route_lit{x}, route_seq{x}, "
        f"task_out{x});\n"
        f"\n"
        f"  entropy_consumer<{n}>(src_size, total_block_num{x}, task_out{x}, "
        f"route_ll{x},\n"
        f"                   route_off{x}, route_ml{x}, route_lit{x}, "
        f"route_seq{x},\n"
        f"#if ZSTD_ENABLE_DICTIONARY\n"
        f"{dict_args}\n"
        f"#endif\n"
        f"                   literal_counts_block{x},\n"
        f"                   literal_counts_block1{x},\n"
        f"                   literal_block{x}, "
        f"literal_context{x},\n"
        f"                   ll_counts_block{x}, ll_count_context{x}, "
        f"off_counts_block{x},\n"
        f"                   off_count_context{x}, ml_counts_block{x}, "
        f"ml_count_context{x},\n"
        f"                   sequence_block{x}, sequence_buffer_count{x},\n"
        f"                   lit_table_words[{s}], enc1_words[{s}], "
        f"enc2_words[{s}],\n"
        f"                   enc3_words[{s}], enc4_words[{s}], "
        f"seq_header_words[{s}],\n"
        f"                   seq_words[{s}], table_patch[{s}], encoded_patch[{s}],\n"
        f"                   raw_patch[{s}], sequence_patch[{s}], {meta_out});"
    )


def dict_streams_decl(L):
    raw = "_raw" if L.multi_set else ""
    out = [
        "  hls::stream<DictHashTableWord> dict_window_word_stream;",
        f"  hls::stream<DictHashTableWord> dict_window_p[{L.total}];",
        f"  hls::stream<ap_uint<64>> dict_huf_word_stream{raw};",
        f"  hls::stream<ap_uint<128>> dict_of_fse_word_stream{raw};",
        f"  hls::stream<ap_uint<128>> dict_ml_fse_word_stream{raw};",
        f"  hls::stream<ap_uint<128>> dict_ll_fse_word_stream{raw};",
        f"  hls::stream<ap_uint<64>> dict_fse_state_word_stream{raw};",
    ]
    if L.multi_set:
        out += [
            f"  hls::stream<ap_uint<64>> dict_huf_fan[{L.nsets}];",
            f"  hls::stream<ap_uint<128>> dict_of_fse_fan[{L.nsets}];",
            f"  hls::stream<ap_uint<128>> dict_ml_fse_fan[{L.nsets}];",
            f"  hls::stream<ap_uint<128>> dict_ll_fse_fan[{L.nsets}];",
            f"  hls::stream<ap_uint<64>> dict_fse_state_fan[{L.nsets}];",
        ]
    out += [
        "#if ZSTD_HASH8_ENABLED",
        "  hls::stream<DictHashTableWord>",
        "      long_dict_table_word_stream[DICT_HASH_TABLE_COPIES];",
        "  hls::stream<LongDictLookupRequest>",
        "      long_dict_request[DICT_HASH_LOOKUP_LANES];",
        "  hls::stream<DictHashHit> long_dict_hit[DICT_HASH_LOOKUP_LANES];",
        "#endif",
        "#if ZSTD_HASH4_ENABLED",
        "  hls::stream<DictHashTableWord>",
        "      dict_table_word_stream[DICT_HASH_TABLE_COPIES];",
        "  hls::stream<ShortDictLookupRequest> "
        "dict_request[DICT_HASH_LOOKUP_LANES];",
        "  hls::stream<DictHashHit> dict_hit[DICT_HASH_LOOKUP_LANES];",
        "#endif",
        "#pragma HLS STREAM variable = dict_window_word_stream",
        "#pragma HLS STREAM variable = dict_window_p",
        "#if ZSTD_HASH8_ENABLED",
        "#pragma HLS STREAM variable = long_dict_table_word_stream",
        "#pragma HLS STREAM variable = long_dict_request depth = 8",
        "#pragma HLS STREAM variable = long_dict_hit depth = 8",
        "#endif",
        "#if ZSTD_HASH4_ENABLED",
        "#pragma HLS STREAM variable = dict_table_word_stream",
        "#pragma HLS STREAM variable = dict_request depth = 8",
        "#pragma HLS STREAM variable = dict_hit depth = 8",
        "#endif",
    ]
    return "\n".join(out)


def dict_read_calls(L):
    raw = "_raw" if L.multi_set else ""
    out = [
        "  read_dictionary(dict_content, dict_size, dict_window_word_stream,",
        f"                  dict_huf_word_stream{raw}, "
        f"dict_of_fse_word_stream{raw},",
        f"                  dict_ml_fse_word_stream{raw}, "
        f"dict_ll_fse_word_stream{raw},",
        f"                  dict_fse_state_word_stream{raw});",
        f"  dict_window_fanout<{L.total}>(dict_size, dict_window_word_stream,",
        "                     dict_window_p);",
    ]
    if L.multi_set:
        out += [
            f"  dict_entropy_fanout<{L.nsets}>(",
            "      dict_huf_word_stream_raw, dict_of_fse_word_stream_raw,",
            "      dict_ml_fse_word_stream_raw, dict_ll_fse_word_stream_raw,",
            "      dict_fse_state_word_stream_raw,",
            "      dict_huf_fan, dict_of_fse_fan, dict_ml_fse_fan,",
            "      dict_ll_fse_fan, dict_fse_state_fan);",
        ]
    return "\n".join(out)


def gen_top(L, beats):
    overlap_roles = {"out_lit_table"}
    for role, setting in (("out_enc1", "LIT_ENC_BURST_BEATS"),
                          ("out_seq_header", "SEQ_HEADER_BURST_BEATS")):
        if beats[setting] >= 8:
            overlap_roles.add(role)
    set_of = ", ".join(str(v) for v in L.set_of)
    local_of = ", ".join(str(v) for v in L.local_of)
    sig_dict = PARAM_SEP.join(kernel_params(L, True, overlap_roles))
    sig_plain = PARAM_SEP.join(kernel_params(L, False, overlap_roles))
    decls = "\n\n".join(set_decls(L, s, beats) for s in range(L.nsets))
    src_readers_dict = source_reader_calls(L, True)
    src_readers_plain = source_reader_calls(L, False)
    prod_dict = "\n".join(producer_calls(L, s, True) for s in range(L.nsets))
    prod_plain = "\n".join(producer_calls(L, s, False) for s in range(L.nsets))
    file_counts = file_count_decls(L)
    consumers = "\n\n".join(consumer_calls(L, s) for s in range(L.nsets))
    streams = writer_streams_decl(L, beats)
    wr_arrays = writer_arrays_decl(L)
    writers = writer_calls(L, overlap_roles)

    return f"""#include "engine_pipeline.hpp"
#include <ap_int.h>
#include <hls_stream.h>
#include <hls_streamofblocks.h>

#if LZ_TOTAL_ENGINES != {L.total} || LZ_NSETS != {L.nsets}
#error "gen_zstd_comp.cpp was generated for LZ_SETS={L.cfg}; regenerate it"
#endif

#define ZSTD_DO_PRAGMA(x) _Pragma(#x)
#define ZSTD_PRAGMA(x) ZSTD_DO_PRAGMA(x)
#define M_AXI_WRITE_BURST(PORT, BUNDLE, BEATS)                                 \\
  ZSTD_PRAGMA(HLS INTERFACE m_axi port = PORT bundle =                         \\
                  BUNDLE max_write_burst_length = BEATS)
#define M_AXI_READ_BURST(PORT, BUNDLE, BEATS)                                  \\
  ZSTD_PRAGMA(HLS INTERFACE m_axi port = PORT bundle = BUNDLE                  \\
                  max_read_burst_length = BEATS num_read_outstanding = 1)

static const ap_uint<8> SET_OF_ENGINE[{L.total}] = {{{set_of}}};
static const ap_uint<8> LOCAL_OF_ENGINE[{L.total}] = {{{local_of}}};

extern "C" {{
#if ZSTD_ENABLE_DICTIONARY
void zstd_comp({sig_dict}) {{
{iface_lines(L, True, overlap_roles)}
#else
void zstd_comp({sig_plain}) {{
{iface_lines(L, False, overlap_roles)}
#endif

{file_counts}

  const ap_uint<32> src_size = total_src_size;

  hls::stream<FileInfo> fi_to_p[{L.total}];
#pragma HLS STREAM variable = fi_to_p depth = 16

#if ZSTD_ENABLE_DICTIONARY
{dict_streams_decl(L)}
#endif

{decls}

{streams}

{wr_arrays}

#pragma HLS DATAFLOW disable_start_propagation
  file_dispatch<{L.nsets}, {L.total}>(src_sizes, num_files, dictionary_id, SET_OF_ENGINE,
                     LOCAL_OF_ENGINE, fi_to_p);

#if ZSTD_ENABLE_DICTIONARY
{dict_read_calls(L)}
#endif

#if ZSTD_ENABLE_DICTIONARY
{src_readers_dict}
{prod_dict}
#if !ZSTD_LZ77_2X
{pair_lookup_calls(L)}
#endif
#else
{src_readers_plain}
{prod_plain}
#endif

{consumers}

{writers}
}}
}}
"""


def main():
    ap = argparse.ArgumentParser()
    group = ap.add_mutually_exclusive_group(required=True)
    group.add_argument("--lz-sets", help="(engines per set, number of sets), e.g. (2,4)")
    group.add_argument(
        "--n-lz", type=int, help="legacy alias for a single set of N engines"
    )
    ap.add_argument("--mode", choices=["plain", "dictionary"], default="plain")
    ap.add_argument("--out-dir", default="./src")
    ap.add_argument("--platform", required=True)
    mapping = ap.add_mutually_exclusive_group()
    mapping.add_argument("--skip-connectivity", action="store_true",
                         help="generate kernel sources without querying platforminfo")
    mapping.add_argument("--connectivity-template", metavar="FILE",
                         help="create an editable DDR[0] port map without querying platforminfo")
    ap.add_argument(
        "--resource-cfg-defines",
        default="",
        help="same -DZSTD_CFG_*=value string passed to the HLS compiler",
    )
    a = ap.parse_args()

    try:
        sets = parse_lz_sets(a.lz_sets if a.lz_sets is not None else f"({a.n_lz},1)")
        validate_resource_defines(a.resource_cfg_defines)
    except ValueError as exc:
        ap.error(str(exc))

    L = Layout(sets)
    if a.connectivity_template:
        try:
            with open(a.connectivity_template, "x") as out:
                out.write(render_connectivity(L, a.mode, "DDR", [0]))
        except OSError as exc:
            ap.error(str(exc))
        return

    beats = read_burst_beats(a.out_dir, a.resource_cfg_defines)
    outs = {
        "gen_layout.hpp": gen_layout(L),
        "gen_zstd_comp.cpp": gen_top(L, beats),
    }
    if not a.skip_connectivity:
        try:
            outs["gen_connectivity.ini"] = gen_connectivity(L, a.mode, a.platform)
        except ValueError as exc:
            ap.error(str(exc))
    changed = []
    for name, content in outs.items():
        if write_if_changed(os.path.join(a.out_dir, name), content):
            changed.append(name)
    print(
        f"[gen_kernel] LZ_SETS={L.cfg} (sets={L.nsets}, engines={L.total}) "
        f"mode={a.mode} -> {a.out_dir} "
        f"({'updated: ' + ', '.join(changed) if changed else 'up to date'})"
    )


if __name__ == "__main__":
    main()
