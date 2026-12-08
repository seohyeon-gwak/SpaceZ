# Modified by the SpaceZ project for kernel generation, linking, and cleanup.
# Copyright 2019-2021 Xilinx, Inc.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

ifneq ($(findstring Makefile, $(MAKEFILE_LIST)), Makefile)
help:
	$(ECHO) "Makefile Usage:"
	$(ECHO) "  make all TARGET=<sw_emu/hw_emu/hw> PLATFORM=<FPGA platform>"
	$(ECHO) "      Command to generate the design for specified Target and Shell."
	$(ECHO) ""
	$(ECHO) "  make run TARGET=<sw_emu/hw_emu/hw> PLATFORM=<FPGA platform>"
	$(ECHO) "      Command to run application in emulation."
	$(ECHO) ""
	$(ECHO) "  make build TARGET=<sw_emu/hw_emu/hw> PLATFORM=<FPGA platform>"
	$(ECHO) "      Command to build xclbin application."
	$(ECHO) ""
	$(ECHO) "  make host"
	$(ECHO) "      Command to build host application."
	$(ECHO) ""
	$(ECHO) "  make clean "
	$(ECHO) "      Command to remove the generated non-hardware files."
	$(ECHO) ""
	$(ECHO) "  make cleanall"
	$(ECHO) "      Command to remove all the generated files."
	$(ECHO) ""

endif

TARGET := hw
VPP_LDFLAGS ?=
include ./utils.mk

NLZ_SUFFIX := .n$(LZ_LAYOUT_SUFFIX)

SWEEP_TAG ?=
ifneq ($(SWEEP_TAG),)
ifneq ($(shell echo '$(SWEEP_TAG)' | grep -E '^[A-Za-z0-9_-]+$$'),$(SWEEP_TAG))
$(error SWEEP_TAG may contain only letters, digits, underscores, and hyphens)
endif
SWEEP_SUFFIX := .cfg$(SWEEP_TAG)
else
SWEEP_SUFFIX :=
endif

BUILD_CONFIG_ID := $(shell printf '%s\n' $(call build_quote,$(ZSTD_BUILD_DEFINE)|$(KERNEL_FREQ)|$(VPP_FLAGS) $(KERNEL_FREQ_FLAGS)|$(VPP_LDFLAGS)$(if $(PLATFORM_DIGEST),|$(PLATFORM_DIGEST))) | python3 -c 'import hashlib,sys;print(hashlib.sha256(sys.stdin.buffer.read()).hexdigest()[:16])')
VARIANT_SUFFIX := $(NLZ_SUFFIX)$(SWEEP_SUFFIX).lz$(LZ77_BYTES)b.hb$(LZ77_HASH_BANKS).$(BUILD_CONFIG_ID)
CONNECTIVITY_FILE ?=
LINK_CONFIG := src/gen_connectivity.ini
LINK_GOALS := $(filter-out host kernel_dict_builder hls,$(if $(MAKECMDGOALS),$(MAKECMDGOALS),all))
ifneq ($(strip $(CONNECTIVITY_FILE)),)
LINK_CONFIG := $(CONNECTIVITY_FILE)
LINK_GOALS :=
MAP_ID := $(shell python3 -c 'import hashlib,pathlib,sys; data=pathlib.Path(sys.argv[1]).read_bytes(); print(hashlib.sha256(data).hexdigest()[:16] if data.strip() else "")' $(call build_quote,$(LINK_CONFIG)) 2>/dev/null)
ifeq ($(MAP_ID),)
$(error Cannot read a nonempty CONNECTIVITY_FILE: $(LINK_CONFIG))
endif
MAP_SUFFIX := .map$(MAP_ID)
endif
TEMP_DIR := ./_x.$(TARGET).$(XSA).$(ZSTD_MODE)$(VARIANT_SUFFIX)
BUILD_DIR := ./build_dir.$(TARGET).$(XSA).$(ZSTD_MODE)$(VARIANT_SUFFIX)$(MAP_SUFFIX)

LINK_OUTPUT := $(BUILD_DIR)/zstd_comp.link.xclbin
PACKAGE_OUT = ./package.$(TARGET).$(ZSTD_MODE)$(VARIANT_SUFFIX)$(MAP_SUFFIX)

CMD_ARGS = $(BUILD_DIR)/zstd_comp.xclbin
CXXFLAGS += -I$(XILINX_XRT)/include -I$(XILINX_VIVADO)/include -Wall -O0 -g -std=c++1y
LDFLAGS += -L$(XILINX_XRT)/lib -pthread -lOpenCL

CXXFLAGS += -Icommon/includes/xcl2
HOST_MAIN ?= src/host/host.cpp
HOST_SRCS += common/includes/xcl2/xcl2.cpp $(HOST_MAIN)
HOST_HDRS += common/includes/xcl2/xcl2.hpp src/dictionary_layout.hpp src/io_layout.hpp \
             src/zstd_config.hpp src/frame_assembly.hpp $(wildcard src/host/*.hpp)
CXXFLAGS += -fmessage-length=0
LDFLAGS += $(HOST_ZSTD_LIBS) -lrt -lstdc++

VPP_FLAGS += --save-temps 


EXECUTABLE = ./zstd_compress_$(ZSTD_MODE)$(VARIANT_SUFFIX)
EMCONFIG_DIR = $(TEMP_DIR)

.PHONY: all clean cleanall emconfig
all: check-platform check-device check-vitis $(EXECUTABLE) $(BUILD_DIR)/zstd_comp.xclbin emconfig

.PHONY: host
host: $(EXECUTABLE)

.PHONY: build
build: check-vitis check-device $(BUILD_DIR)/zstd_comp.xclbin

.PHONY: hls
hls: check-vitis check-device $(TEMP_DIR)/zstd_comp.xo

.PHONY: xclbin
xclbin: build

KERNEL_SRC := src/gen_zstd_comp.cpp
GEN_ARGS := --lz-sets $(call build_quote,$(LZ_SETS)) --mode $(ZSTD_MODE) --platform $(PLATFORM_ARG)

.PHONY: connectivity_template
connectivity_template:
	python3 tools/gen_kernel.py $(GEN_ARGS) --connectivity-template manual_connectivity.ini

.PHONY: gen_kernel
gen_kernel:
	python3 tools/gen_kernel.py $(GEN_ARGS) --out-dir ./src $(if $(LINK_GOALS),,--skip-connectivity) --resource-cfg-defines=$(call build_quote,$(RESOURCE_CFG_DEFINES))

$(KERNEL_SRC) src/gen_layout.hpp src/gen_connectivity.ini: | gen_kernel
	@test -f "$@"
$(EXECUTABLE): src/gen_layout.hpp
KERNEL_HDRS := $(shell find src -type f \( -name "*.hpp" -o -name "*.h" \))

$(TEMP_DIR)/zstd_comp.xo: $(KERNEL_SRC) $(KERNEL_HDRS)
	mkdir -p $(TEMP_DIR)
	v++ -c $(VPP_FLAGS) $(KERNEL_FREQ_FLAGS) $(ZSTD_BUILD_DEFINE) -t $(TARGET) --platform $(PLATFORM_ARG) -k zstd_comp --temp_dir $(TEMP_DIR)  -I'$(<D)' -o'$@' '$<'
	
$(BUILD_DIR)/zstd_comp.xclbin: $(TEMP_DIR)/zstd_comp.xo $(if $(MAP_ID),,$(LINK_CONFIG))
	mkdir -p $(BUILD_DIR)
	v++ -l $(VPP_FLAGS) $(KERNEL_FREQ_FLAGS) $(VPP_LDFLAGS) --config $(call build_quote,$(LINK_CONFIG)) -t $(TARGET) --platform $(PLATFORM_ARG) --temp_dir $(TEMP_DIR) -o'$(LINK_OUTPUT)' $<
	v++ -p $(LINK_OUTPUT) $(VPP_FLAGS) $(KERNEL_FREQ_FLAGS) -t $(TARGET) --platform $(PLATFORM_ARG) --package.out_dir $(PACKAGE_OUT) -o $(BUILD_DIR)/zstd_comp.xclbin

$(EXECUTABLE): $(HOST_SRCS) $(HOST_HDRS) $(HOST_ZSTD_DEPS) $(MAKEFILE_LIST) | check-xrt
		g++ -o $@ $(HOST_SRCS) $(CXXFLAGS) $(LDFLAGS)

emconfig:$(EMCONFIG_DIR)/emconfig.json
$(EMCONFIG_DIR)/emconfig.json:
	emconfigutil --platform $(PLATFORM_ARG) --od $(EMCONFIG_DIR)

run: all
ifeq ($(TARGET),$(filter $(TARGET),sw_emu hw_emu))
	cp -rf $(EMCONFIG_DIR)/emconfig.json .
	XCL_EMULATION_MODE=$(TARGET) $(EXECUTABLE) $(CMD_ARGS)
else
	$(EXECUTABLE) $(CMD_ARGS)
endif

.PHONY: test
test: $(EXECUTABLE)
ifeq ($(TARGET),$(filter $(TARGET),sw_emu hw_emu))
	XCL_EMULATION_MODE=$(TARGET) $(EXECUTABLE) $(CMD_ARGS)
else
	$(EXECUTABLE) $(CMD_ARGS)
endif

clean:
	@host=$(call build_quote,zstd_compress_$(ZSTD_MODE)$(VARIANT_SUFFIX)); \
	[[ "$$host" != */* ]] && rm -f -- "./$$host" ./emconfig.json

cleanall: clean
	@test ! -L src && test ! -L tools
	rm -f -- src/gen_zstd_comp.cpp src/gen_connectivity.ini src/gen_layout.hpp tools/kernel_dict_builder
	@set -e; shopt -s nullglob; \
	variant='(plain|dictionary)\.n[1-8](_[1-8])*(\.cfg[A-Za-z0-9_-]+)?\.lz[12]b\.hb[248]\.[0-9a-f]{16}'; \
	for path in zstd_compress_* _x.* build_dir.* package.*; do \
	    if [[ -f "$$path" && "$$path" =~ ^zstd_compress_$$variant$$ ]]; then \
	        rm -f -- "./$$path"; \
	    elif [[ -d "$$path" && "$$path" =~ ^((build_dir|_x)\.(hw|hw_emu|sw_emu)\..+|package\.(hw|hw_emu|sw_emu))\.$$variant(\.map[0-9a-f]{16})?$$ ]]; then \
	        rm -rf -- "./$$path"; \
	    fi; \
	done
