<h1><img src="docs/images/spacez.svg" alt="SpaceZ" width="210"></h1>

SpaceZ helps you design and build **Zstandard (Zstd) compression accelerators for FPGAs**. It supports Zstd levels 1–3 and optional dictionary compression. You can tune [parameters](#build-parameters) such as block size, window size, hash table sizes, and dictionary capacity. SpaceZ then recommends the design with the highest estimated throughput for your workload within your FPGA resource budget.

## Quick start

Start with the SpaceZ terminal UI (TUI). You can explore designs and estimate resource use and throughput with Python alone. You only need the FPGA tools when you build or run a kernel.

Clone SpaceZ and install the Python dependencies.

```bash
git clone https://github.com/seohyeon-gwak/SpaceZ.git
cd SpaceZ
python3 -m venv .venv
.venv/bin/python -m pip install -r requirements-tui.txt
```

SpaceZ fetches the pinned Zstandard submodule on the first host, dictionary converter, or benchmark build. To prepare for offline builds, run `git submodule update --init -- third_party/zstd` while connected.

Hardware builds can take several hours, so we recommend running the TUI in `tmux`.

```bash
tmux new -s spacez .venv/bin/python tools/resource_tui.py
```

| Choose | What you can do |
| --- | --- |
| [**Design Explorer**](#design-explorer) | Select a workload and an FPGA resource budget, compare layouts, and build a custom kernel. |
| [**Generate Kernel Dictionary**](#generate-kernel-dictionary) | Convert a trained Zstandard dictionary into a `.kdict` file for a saved application. |
| [**Benchmarks**](#benchmarks) | Build eight benchmark configurations, measure them on a U55C, or view saved results. |

Use **Home** to switch modes. For scripts and unattended runs, see the [command-line guide](#command-line-guide).

After a **Design Explorer** build, [run the host](#run-the-host) to compress your files. Use the same build command with `make test` in place of `make build`.

### Hardware setup

SpaceZ was tested with **Vitis and Vivado 2023.2** on the **AMD Alveo U55C** (`xilinx_u55c_gen3x16_xdma_3_202210_1`). Other tool versions and platforms have not been fully validated.

For hardware builds, use Linux with Git, GNU Make, C and C++ compilers, and Python 3. The host builds and links Zstandard from the submodule by default. Load the Vitis, Vivado, and XRT environments **before launching the TUI** so the build inherits them.

## Design Explorer

Try the Cloudflare dictionary profile on the Alveo U55C. You can follow the first four steps without an FPGA.

1. **Platform** — Select **Alveo U55C**.
2. **Application** — Select **Cloudflare (dictionary)** for 1 KiB blocks or [add your own application](#add-an-application).
3. **Policy** — Keep the **25%** resource budget and **300 MHz** target. Select **Next** to run design space exploration (DSE).
4. **Result** — Expect `LZ_SETS=(2,3)` and an estimated **1,870.22 MB/s**. Each of the three sets has two LZ77 engines sharing one entropy engine. Choose **Manual layout** to compare another configuration.
5. **Build** — Select **Use recommendation** to review the Make command. After [setting up the hardware tools](#hardware-setup), [check the build target](#set-the-hardware-build-target) and select **Start detached HW build**. The command and log are saved in `build_plans/`.

![SpaceZ recommendation for Cloudflare dictionary compression with a 25% U55C resource budget](docs/images/tui-result.png)

### Set the hardware build target

The device profile sets the resource budget for DSE. **Make PLATFORM** selects the hardware that Vitis builds for. The Cloudflare example uses the U55C for both.

1. In **Design Explorer → Platform**, select a profile and choose **Edit selected**.
2. Set **Make PLATFORM** to the installed Vitis platform name (for example, `xilinx_u55c_gen3x16_xdma_3_202210_1`) or the full path to its `.xpfm` file. Spaces are supported in directory names only.
3. Choose **Save Platform**. On the **Build** screen, check `PLATFORM` and `KERNEL_FREQ` before starting. The clock target comes from **Policy**.

This setting applies to the selected profile only. All eight configurations in **Benchmarks** target the U55C.

SpaceZ queries `platforminfo` for the target's memory banks and prefers HBM when both HBM and DDR are available. To preview the port assignments without compiling, run the following with the same platform, mode, and layout as your build.

```bash
make gen_kernel PLATFORM=xilinx_u55c_gen3x16_xdma_3_202210_1 ZSTD_MODE=dictionary LZ_SETS='(2,3)'
cat src/gen_connectivity.ini
```

If the query fails or the linker rejects the selected banks, see [Manual memory mapping](#manual-memory-mapping).

### How layouts are selected

In `LZ_SETS=(n,k)`, each of the `k` identical sets has `n` LZ77 engines and one entropy engine. DSE recommends the highest estimated throughput that fits the resource and optional bandwidth limits. Ties favor fewer LUTs, then fewer engines. After editing a manual layout, select **Evaluate layout** again before using it.

The throughput model covers 1–6 engines per set and blocks from 1 to 128 KiB. It assumes one block per input, capped at the maximum file size. For a 512 B block, the estimate uses 1 KiB while the kernel still uses 512 B.

### Add a platform

Choose **Platform → Add new platform**. Enter the full device capacities for LUT, FF, BRAM36, URAM288, and DSP. Set the percentage separately in **Policy**. Enter DRAM bandwidth in GB/s if you want to limit bandwidth too.

### Add an application

To try the Cloudflare settings without changing the bundled profile, create a separate application.

1. In **Design Explorer → Application**, choose **Add new application**.
2. Enter a unique **Key** (`my-cloudflare`), a display **Name** (`My Cloudflare`), and a short **Scenario** (`1 KiB network payloads`). Choose `plain` or `dictionary` under **Mode**. Use `dictionary` for this example.
3. Enter the eight [application parameters](#application-parameters) below. Use base-2 logs, so a 1 KiB block is `10`.
4. Choose **Save Application**. The TUI selects the new profile automatically. Continue to **Policy** and select **Next** to run DSE.

| Parameter | Value | Parameter | Value |
| --- | ---: | --- | ---: |
| `WINDOW_LOG` | 17 | `BLOCK_LOG` | 10 |
| `CHAIN_LOG` | 15 | `HASH_TABLE_LOG` | 0 |
| `SRC_SHORT_HASH_LOG` | 15 | `SRC_LONG_HASH_LOG` | 0 |
| `DICT_CAPACITY_LOG` | 16 | `MAX_FILE_LOG` | 17 |

**Compression levels.** For levels 1–2, use only the short hash table (4-byte prefixes), as in the Cloudflare example above. For level 3, also enable the long table (8-byte prefixes). Set `HASH_TABLE_LOG` to at least `3` and `SRC_LONG_HASH_LOG` to the same value or a smaller positive log. For example, use `13` for both to allocate 8,192 entries per table.

Tune the short table with `CHAIN_LOG` and `SRC_SHORT_HASH_LOG`. Increasing a log by one doubles the table capacity. No fixed size separates levels 1 and 2.

The TUI saves both platform and application profiles in [resource_tui_profiles.json](config/resource_tui_profiles.json). To update one later, select it and choose **Edit selected**.

## Generate Kernel Dictionary

Choose **Generate Kernel Dictionary** on the home screen. You need GNU Make and C/C++ compilers. Conversion runs locally without Vitis, XRT, or an FPGA.

1. Select the same **Application** as your kernel. Only dictionary profiles appear. For Cloudflare, check that `DICT_CAPACITY_LOG`, `CHAIN_LOG`, and `HASH_TABLE_LOG` are **16**, **15**, and **0**.
2. Enter the path to a [trained Zstandard dictionary](https://github.com/meta/zstd#dictionary-compression-how-to) in **Source dictionary**. The TUI suggests `trained.kdict` next to `trained.dict`. Edit **Output file** to save it elsewhere.
3. Choose **Generate**. If the output already exists, choose **Overwrite** to replace it or **Cancel** to keep it. The TUI displays the saved path and file size when conversion finishes.

Keep the original `.dict` for verification. See [Dictionary compression](#dictionary-compression) for command-line conversion. SpaceZ converts dictionaries automatically in **Benchmarks**.

## Run the host

The [standard host](src/host/host.cpp) runs your FPGA kernel, assembles one Zstd frame per nonempty input file, and verifies each frame by decompressing it and comparing it with the original. In [Benchmarks](#benchmarks), SpaceZ uses a separate measurement host and handles these settings automatically.

### Run your Design Explorer build

After the build succeeds, open a shell in the repository root with the [hardware tools loaded](#hardware-setup).

**Plain and dictionary** — Set the input directory. To save verified frames, also set an output directory outside the input tree.

```bash
export ZSTD_INPUT_DIR=/path/to/input
export ZSTD_OUTPUT_DIR=/path/to/output  # Optional. Omit for in-memory verification.
```

**Dictionary only** — Set the paths to the original dictionary and its [kernel image](#generate-kernel-dictionary). The same dictionary applies to all input files in this run.

```bash
export ZSTD_DICT_PATH=/path/to/trained.dict
export ZSTD_KDICT_PATH=/path/to/trained.kdict
```

Copy the command from **Design Explorer → Build**, replace only `make build` with `make test`, and run it in the same shell. Make compiles the matching host if needed and runs the existing `.xclbin`. To build and run from scratch, see [Build and run with Make](#build-and-run-with-make).

### Runtime environment variables

| Variable | Required | Description |
| --- | --- | --- |
| `ZSTD_INPUT_DIR` | Both modes | Directory containing the input files. The host scans all subdirectories recursively. |
| `ZSTD_OUTPUT_DIR` | Optional | Directory for verified `.zst` files in either mode. |
| `ZSTD_DICT_PATH` | Dictionary mode only | Path to the original Zstandard dictionary (`.dict`). |
| `ZSTD_KDICT_PATH` | Optional | Path to the kernel dictionary (`.kdict`). Defaults to `${ZSTD_DICT_PATH}.kdict` (for example, `trained.dict.kdict`). |

Keep dictionaries outside the input tree. Each run accepts less than 4 GiB of input in total. Individual files must fit the [application limits](#application-parameters).

### Output and verification

With `ZSTD_OUTPUT_DIR` set, `input/xml/page` becomes `output/xml/page.zst`. The host preserves subdirectories and refuses to overwrite existing files. If verification fails, it reports the affected file, skips saving that frame, and exits with an error.

The summary shows verified file counts, input and compressed sizes, compression ratio, kernel time, and throughput. Throughput excludes host-device transfers, verification, and file writes.

## Benchmarks

<details>
<summary>Run benchmarks on the Alveo U55C</summary>

SpaceZ builds a dedicated [measurement host](experiments/host/benchmark_host.cpp) automatically and verifies all frames in memory.

To view an existing run, choose **Latest Results**. To run the benchmarks, complete the [hardware setup](#hardware-setup) and choose an action below.

| Action | What happens |
| --- | --- |
| **Build / Resume** | Build the eight kernels in order. Skip completed builds and retry interrupted work. No corpus is required. |
| **Measure** | Use existing builds in `benchmark-builds/`. Run each configuration once without warmup, verify every frame, and display the results. |
| **Build & Measure** | Check the input files, run the build queue, then prepare the corpus and measure all eight kernels on the same machine. |
| **Latest Results** | Open the most recent saved tables without accessing the FPGA. |

### Hardware requirements

Measurement requires an available U55C and XRT. If you build on a separate machine, copy the completed `benchmark-builds/` directory to the repository root on the U55C machine and choose **Measure** there.

Before each run, SpaceZ checks the device identity and activity through XRT's `rom.*/VBNV` and `kdsstat` files in Linux sysfs. Measurement stops if the board is busy or its status cannot be verified.

### Prepare the Silesia corpus

Install the `zstd` CLI on the measurement machine. In **Benchmarks**, point **Silesia directory** at the folder containing the 12 original files. You can also set `CORPUS_DIR` before launching the TUI.

```bash
export CORPUS_DIR=/path/to/silesia
tmux new -s spacez .venv/bin/python tools/resource_tui.py
```

```text
silesia/
  dickens  mozilla  mr       nci    ooffice  osdb
  reymont  samba    sao      webster  xml    x-ray
```

Choose **Measure** for existing builds or **Build & Measure** for the full workflow. SpaceZ prepares the inputs before timing the kernels.

1. Split each original file into 1, 4, and 8 KiB chunks, keeping the last chunk at its actual length.
2. Train one Zstandard dictionary of up to 64 KiB per file using all its 1 KiB chunks. The Cloudflare benchmark evaluates those same chunks.
3. Convert the 12 dictionaries to `.kdict` images with the Cloudflare build's converter.

SpaceZ keeps the originals intact and reuses chunks and trained dictionaries under `benchmark-results/corpora/<hash>/`. Allow space for 284,598 chunk files. Kernel dictionaries are stored with each measurement. The benchmark was tested with Zstd 1.4.8.

If you already have `silesia_1/`, `silesia_4/`, `silesia_8/`, and `silesia_1_dicts/`, select their parent directory to reuse them directly.

### Monitor and resume a run

Check `benchmark-results/logs/` for queue output and `benchmark-builds/<case>/build.log` for compiler progress. If a build stops, choose **Build / Resume** to skip completed builds and retry the interrupted one.

After each successful build, the runner removes Vitis scratch files and keeps the command, log, host executable, xclbin, routed utilization report, and clock information. The Cloudflare build also keeps the dictionary converter.

Keep each case directory intact, including `build.json` and `complete`. Before resuming or measuring, SpaceZ checks the benchmark build command and verifies the SHA-256 checksums of the binaries and reports.

### Configurations and results

The first four builds use DSE with a 25% resource budget and a 300 MHz target. The runner checks the selected layouts against the layouts below before starting. All eight kernels run on the U55C.

| Order | Configuration | Block | Resource budget device | Short / long hash logs | LZ_SETS |
| ---: | --- | ---: | --- | --- | --- |
| 1 | Cloudflare, dictionary (L1) | 1 KiB | Alveo U55C | 15 / off | (2,3) |
| 2 | RocksDB (L3) | 8 KiB | Versal Prime VM1802 | 14 / 14 | (3,2) |
| 3 | ZFS (L3) | 8 KiB | Kintex UltraScale+ KU15P | 13 / 13 | (3,1) |
| 4 | zram (L3) | 4 KiB | Versal AI Edge VE2802 | 14 / 14 | (4,1) |
| 5 | zram baseline, 1 byte/cycle, epoch off | 4 KiB | VE2802 | 14 / 14 | (1,1) |
| 6 | zram + epoch, 1 byte/cycle | 4 KiB | VE2802 | 14 / 14 | (1,1) |
| 7 | zram + two-byte processing | 4 KiB | VE2802 | 14 / 14 | (1,1) |
| 8 | ZFS (L1) | 8 KiB | KU15P | 13 / off | (4,1) |

The zram ablation study uses builds 5, 6, 7, then 4. All four enable block pipelining and use the same entropy encoder.

Each measurement session saves `tables.md`, `results.json`, and run logs in `benchmark-results/<timestamp>/`.

- **Application Benchmarks** — Throughput, routed kernel resource use, and achieved clock for each application. External bandwidth uses reconstructed AXI reads and an upper bound on writes divided by the OpenCL device-event duration.
- **Ablation Study** — Speedup over the one-byte zram baseline. The 4:1 layout reuses the zram application result.
- **ZFS Level 1 Benchmark** — Throughput and compression ratio for ZFS at level 1.

Throughput uses input MB divided by elapsed time from kernel enqueue to queue completion at the achieved clock. Cloudflare includes all 12 ordered enqueues and one completion. Transfers and decompression checks are outside the timed interval. Compression ratio is total input bytes divided by total frame bytes, excluding shared dictionaries.

</details>

## Command-line guide

### Run benchmarks from the command line

Choose the command that matches your starting point. Set `CORPUS_DIR` as shown in [Prepare the Silesia corpus](#prepare-the-silesia-corpus) before measuring.

```bash
python3 experiments/build.py --dry-run                 # Preview the eight commands
python3 experiments/build.py                           # Build or resume
python3 experiments/build.py --measure "$CORPUS_DIR"   # Build, then measure
python3 experiments/measure.py                         # Measure existing builds
python3 experiments/measure.py --report "benchmark-results/<timestamp>/results.json"
```

Use `--output /path/to/builds` with the build script and `--builds /path/to/builds` with the measurement script to use another disk. To refresh compatible measurement hosts, run `python3 experiments/build.py --hosts-only --output /path/to/builds` in the build environment.

Measurement requires a complete build with matching checksums. The report command expects one verified run per configuration without warmup.

### Build and run with Make

After [hardware setup](#hardware-setup), try plain compression with input files of up to 1 KiB each. Pass the same Vitis platform to both commands. Make does not read TUI profiles.

```bash
platform=xilinx_u55c_gen3x16_xdma_3_202210_1
make all PLATFORM="$platform"
ZSTD_INPUT_DIR=/path/to/input make run PLATFORM="$platform"
```

For dictionary mode or file output, see [Run the host](#run-the-host).

### Manual memory mapping

If automatic mapping fails, use a separate connectivity file. Start with the same `PLATFORM`, `ZSTD_MODE`, and `LZ_SETS` as your build. You can also copy the Make command from **Design Explorer → Build** and append `CONNECTIVITY_FILE=manual_connectivity.ini`.

1. **Create a port map.** If the automatic query succeeded for this configuration, copy `src/gen_connectivity.ini` to `manual_connectivity.ini`. If the query failed, generate a template without `platforminfo` instead.

   ```bash
   make connectivity_template ZSTD_MODE=dictionary LZ_SETS='(2,3)'
   ```

2. **Edit `manual_connectivity.ini`.** The template starts every port on `DDR[0]`. For the U55C, replace all of those assignments with HBM banks. Keep the port names unchanged.

   <details>
   <summary>Cloudflare (dictionary) on U55C — full HBM mapping</summary>

   ```ini
   [connectivity]
   sp=zstd_comp_1.dict_hash_and_src_s0:HBM[0]
   sp=zstd_comp_1.dict_hash_and_src_s1:HBM[0]
   sp=zstd_comp_1.dict_hash_and_src_s2:HBM[0]
   sp=zstd_comp_1.dict_content:HBM[2]
   sp=zstd_comp_1.src_sizes:HBM[2]
   sp=zstd_comp_1.out_lit_table:HBM[4]
   sp=zstd_comp_1.out_enc1:HBM[6]
   sp=zstd_comp_1.out_enc2:HBM[8]
   sp=zstd_comp_1.out_enc3:HBM[10]
   sp=zstd_comp_1.out_enc4:HBM[12]
   sp=zstd_comp_1.out_raw_s0:HBM[14]
   sp=zstd_comp_1.out_raw_s1:HBM[14]
   sp=zstd_comp_1.out_raw_s2:HBM[14]
   sp=zstd_comp_1.out_seq_header:HBM[2]
   sp=zstd_comp_1.out_seq:HBM[16]
   sp=zstd_comp_1.out_meta:HBM[2]
   ```

   </details>

3. **Build with the edited file.** This command uses the Cloudflare profile from Design Explorer. SpaceZ skips automatic memory detection and passes the file directly to the Vitis linker.

   ```bash
   cfg='-DZSTD_CFG_WINDOW_LOG=17 -DZSTD_CFG_BLOCK_LOG=10'
   cfg="$cfg -DZSTD_CFG_CHAIN_LOG=15 -DZSTD_CFG_HASH_TABLE_LOG=0"
   cfg="$cfg -DZSTD_CFG_SRC_SHORT_HASH_LOG=15 -DZSTD_CFG_SRC_LONG_HASH_LOG=0"
   cfg="$cfg -DZSTD_CFG_DICT_CAPACITY_LOG=16 -DZSTD_CFG_MAX_FILE_LOG=17"
   make build PLATFORM=xilinx_u55c_gen3x16_xdma_3_202210_1 \
     ZSTD_MODE=dictionary LZ_SETS='(2,3)' RESOURCE_CFG_DEFINES="$cfg" \
     CONNECTIVITY_FILE=manual_connectivity.ini
   ```

Keep the same `CONNECTIVITY_FILE` for `make all` and `make run`. Omit it to restore automatic mapping. If you change the mode or number of sets, rename the old file and generate a fresh template so the port names match.

## Build parameters

| Make parameter | Meaning |
| --- | --- |
| `TARGET` | Build for hardware (`hw`, default), hardware emulation (`hw_emu`), or software emulation (`sw_emu`). |
| `PLATFORM` | Installed Vitis platform name or path to its `.xpfm`. |
| `CONNECTIVITY_FILE` | Optional Vitis connectivity file for [manual memory mapping](#manual-memory-mapping). By default, SpaceZ detects the banks automatically. |
| `ZSTD_MODE` | `plain` (default) or `dictionary`. |
| `LZ_SETS` | `(n,k)` creates `k` sets (1–64), each with `n` LZ77 engines (1–8) sharing one entropy engine. The total must satisfy `n × k ≤ 256`. Defaults to `(1,1)`. Quote the pair in shell commands. |
| `KERNEL_FREQ` | Requested hardware kernel clock in MHz (default 300). |
| `RESOURCE_CFG_DEFINES` | Space-separated compiler definitions passed as one quoted Make argument, as in the example below. |

### Application parameters

The TUI uses the names below. On the command line, prefix each name with `-DZSTD_CFG_`. Sizes are base-2 logs of bytes and hash sizes are base-2 logs of entry counts. For example, `BLOCK_LOG=13` selects 8 KiB blocks.

| Parameter | Default | Controls |
| --- | ---: | --- |
| `WINDOW_LOG` | 10 | LZ77 history window. The log must be at most 31 and at least 10 when files can exceed the window. |
| `BLOCK_LOG` | 10 | Uncompressed bytes per Zstd block. With the default bursts, use 9–17 and keep the block within the window. |
| `MAX_FILE_LOG` | 10 | Position capacity for one file. Use 9–39 and cover both the window and dictionary capacity. For dictionary profiles, reserve space for the dictionary plus at least one block. |
| `DICT_CAPACITY_LOG` | 10 | Maximum dictionary content the kernel can load. Use 6–31 for 64-byte alignment and a 32-bit capacity. |
| `CHAIN_LOG` | 12 | Short dictionary hash table (4-byte prefixes). |
| `HASH_TABLE_LOG` | 13 | Long dictionary hash table (8-byte prefixes). |
| `SRC_SHORT_HASH_LOG` | 12 | Short hash table for the current input. Must be at most `CHAIN_LOG`. |
| `SRC_LONG_HASH_LOG` | 13 | Long hash table for the current input. Must be at most `HASH_TABLE_LOG`. |

For each enabled pair, set the capacity log (`CHAIN_LOG` or `HASH_TABLE_LOG`) to `3`–`31`. With the default two hash banks, the source log can range from `1` to the capacity log. Set both logs to `0` to disable a pair. Keep at least one pair enabled.

For four sets of two engines and 4 KiB blocks and files:

```bash
cfg='-DZSTD_CFG_WINDOW_LOG=12 -DZSTD_CFG_BLOCK_LOG=12 -DZSTD_CFG_MAX_FILE_LOG=12'
ZSTD_INPUT_DIR=/path/to/input make run LZ_SETS='(2,4)' RESOURCE_CFG_DEFINES="$cfg"
```

Use the same options for `make all` and `make run`. Concurrent builds with different configurations need separate source directories because they generate the kernel in `src/`.

## Dictionary compression

SpaceZ uses two files. The FPGA reads a precomputed kernel image (`.kdict`), and the host uses the original Zstandard dictionary (`.dict`) to verify decompression. Keep both files together.

In **Benchmarks**, SpaceZ converts the 12 Cloudflare dictionaries automatically during measurement. For a custom run, follow the steps below from the repository root in the same Bash session.

If you already used [Generate Kernel Dictionary](#generate-kernel-dictionary), set `dict` and `opts` below and skip the two converter commands.

### 1. Build the converter and create the .kdict file

Use the same settings as your kernel. This example matches **Cloudflare (dictionary)** on the U55C and allows up to 64 KiB of dictionary content. Conversion does not require an FPGA. Choose a separate output path. The converter replaces existing regular output files and rejects symbolic links and aliases of the input file.

```bash
dict=/path/to/trained.dict
cfg='-DZSTD_CFG_WINDOW_LOG=17 -DZSTD_CFG_BLOCK_LOG=10'
cfg="$cfg -DZSTD_CFG_CHAIN_LOG=15 -DZSTD_CFG_HASH_TABLE_LOG=0"
cfg="$cfg -DZSTD_CFG_SRC_SHORT_HASH_LOG=15 -DZSTD_CFG_SRC_LONG_HASH_LOG=0"
cfg="$cfg -DZSTD_CFG_DICT_CAPACITY_LOG=16 -DZSTD_CFG_MAX_FILE_LOG=17"
opts=(PLATFORM=xilinx_u55c_gen3x16_xdma_3_202210_1 ZSTD_MODE=dictionary
      LZ_SETS='(2,3)' RESOURCE_CFG_DEFINES="$cfg")

make kernel_dict_builder "${opts[@]}"
./tools/kernel_dict_builder "$dict" trained.kdict
```

If the source dictionary changes, rerun the converter. If `DICT_CAPACITY_LOG`, `CHAIN_LOG`, or `HASH_TABLE_LOG` changes, rebuild the converter with the new settings and regenerate the image.

### 2. Run with the matching files

After [hardware setup](#hardware-setup), use the [runtime environment variables](#runtime-environment-variables) to select the files.

```bash
ZSTD_INPUT_DIR=/path/to/input ZSTD_DICT_PATH="$dict" ZSTD_KDICT_PATH=trained.kdict \
    make run "${opts[@]}"
```

## Source layout

The build generates the top-level kernel (`src/gen_zstd_comp.cpp`) from the selected configuration.

| Path | Description |
| --- | --- |
| [`src/engine_pipeline.hpp`](src/engine_pipeline.hpp) | LZ77 and entropy engine integration |
| [`src/lz77/`](src/lz77/) | Hash tables, match finding, and sequence generation |
| [`src/entropy/`](src/entropy/) | Huffman and FSE encoding |
| [`src/writer/`](src/writer/) | Compressed output and memory writers |
| [`src/dictionary/`](src/dictionary/) | Dictionary parsing and preprocessing |
| [`src/host/`](src/host/) | Standard host, shared input preparation, OpenCL buffers, frame assembly, and verification |
| [`src/zstd_config.hpp`](src/zstd_config.hpp) | Hardware configuration parameters |
| [`tools/gen_kernel.py`](tools/gen_kernel.py) | Kernel and memory connectivity generation |
| [`tools/models/`](tools/models/) | Resource estimation, throughput modeling, and design space exploration |
| [`tools/resource_tui.py`](tools/resource_tui.py) | Interactive configuration and build interface |
| [`experiments/`](experiments/) | Benchmark scripts |
| [`experiments/host/`](experiments/host/) | Measurement host, dictionary runs, and external memory traffic accounting |

## License

SpaceZ is licensed under the [Apache License 2.0](LICENSE). See [Third-party notices](THIRD_PARTY_NOTICES.md) for the Xilinx build and host code and the bundled Zstandard library.
