# Third-party notices

## Xilinx build scripts and OpenCL helpers

Copyright 2019–2021 Xilinx, Inc.

The [Makefile](Makefile), [Alveo build rules](makefile_us_alveo.mk), and
[xcl2 helpers](common/includes/xcl2/) carry Xilinx copyright notices and are
distributed under the [Apache License 2.0](LICENSE). SpaceZ adapted the build
rules for kernel generation, dictionary support, linking, and cleanup.

The bundled `xcl2.cpp` and `xcl2.hpp` match the files in
[Xilinx Vitis Accel Examples 2023.2](https://github.com/Xilinx/Vitis_Accel_Examples/tree/d1a35c3999a7a5ae32a450b8800bc329edbb261d/common/includes/xcl2).

## Zstandard

Copyright (c) Meta Platforms, Inc. and affiliates. All rights reserved.

SpaceZ uses [facebook/zstd at 5c7b7bad](https://github.com/facebook/zstd/tree/5c7b7bad26808e6b40ac3b3d0075466e27738a9d) as a Git submodule
for host verification and kernel dictionary conversion. SpaceZ uses the
[BSD license](https://github.com/facebook/zstd/blob/5c7b7bad26808e6b40ac3b3d0075466e27738a9d/LICENSE) option.

When redistributing binaries containing this library under the BSD option,
include the full BSD notice and disclaimer from `third_party/zstd/LICENSE` in
the documentation or other materials accompanying the binaries.
