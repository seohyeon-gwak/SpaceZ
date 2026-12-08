# Modified by the SpaceZ project for configurable Zstd kernels and dictionary builds.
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
SHELL := /bin/bash
.DEFAULT_GOAL := all

ifneq ($(findstring $$,$(value PLATFORM)$(value DEVICE)),)
$(error PLATFORM and DEVICE must be literal platform names or .xpfm paths)
endif

ZSTD_MODE ?= plain
ifeq ($(ZSTD_MODE),dictionary)
ZSTD_ENABLE_DICTIONARY := 1
HOST_SRCS += ./src/dictionary/kernel_dictionary.cpp
HOST_HDRS += src/dictionary/kernel_dictionary.hpp
else ifeq ($(ZSTD_MODE),plain)
ZSTD_ENABLE_DICTIONARY := 0
else
$(error ZSTD_MODE must be plain or dictionary)
endif

build_quote = '$(subst ','"'"',$(1))'

ifdef N_LZ
LZ_SETS ?= ($(N_LZ),1)
endif
LZ_SETS ?= (1,1)
LZ_LAYOUT_SUFFIX := $(shell python3 tools/models/lz_layout.py $(call build_quote,$(LZ_SETS)))
ifeq ($(LZ_LAYOUT_SUFFIX),)
$(error Invalid LZ_SETS)
endif

LZ77_BYTES ?= 2
LZ77_HASH_BANKS ?= 2
ifneq ($(words $(LZ77_BYTES)),1)
$(error Invalid LZ77_BYTES)
endif
ifeq ($(filter 1 2,$(LZ77_BYTES)),)
$(error Invalid LZ77_BYTES)
endif
ifneq ($(words $(LZ77_HASH_BANKS)),1)
$(error LZ77_HASH_BANKS must be a single value)
endif
ifeq ($(filter $(LZ77_HASH_BANKS),2 4 8),)
$(error LZ77_HASH_BANKS must be 2, 4 or 8)
endif
$(foreach option,HUF_BYTES HUF_TABLE_LANES LITERAL_SORT,$(if $(filter-out undefined,$(origin $(option))),$(error $(option) is fixed in this release)))

RESOURCE_CFG_DEFINES ?=
ZSTD_BUILD_DEFINE := -DZSTD_ENABLE_DICTIONARY=$(ZSTD_ENABLE_DICTIONARY) -DZSTD_LZ77_BYTES=$(LZ77_BYTES) -DZSTD_LZ77_HASH_BANKS=$(LZ77_HASH_BANKS)
ZSTD_BUILD_DEFINE += -DZSTD_HAVE_GEN_LAYOUT=1 $(RESOURCE_CFG_DEFINES)
CXXFLAGS += $(ZSTD_BUILD_DEFINE)

PLATFORM_BLOCKLIST += nodma 
PLATFORM ?= $(if $(DEVICE),$(DEVICE),xilinx_u55c_gen3x16_xdma_3_202210_1)
HOST_ZSTD_ROOT ?= third_party/zstd
ifneq ($(strip $(HOST_ZSTD_ROOT)),)
HOST_ZSTD_CFLAGS ?= -I$(HOST_ZSTD_ROOT)/lib
HOST_ZSTD_LIBS ?= $(HOST_ZSTD_ROOT)/lib/libzstd.a
HOST_ZSTD_DEPS := $(HOST_ZSTD_ROOT)/lib/zstd.h $(HOST_ZSTD_ROOT)/lib/libzstd.a
else
HOST_ZSTD_CFLAGS ?=
HOST_ZSTD_LIBS ?= -lzstd
endif
CXXFLAGS += $(HOST_ZSTD_CFLAGS)

include makefile_us_alveo.mk

.PHONY: kernel_dict_builder ensure-zstd
DICT_BUILDER_ZSTD := third_party/zstd/lib/libzstd.a

ensure-zstd:
	python3 tools/ensure_zstd.py

$(DICT_BUILDER_ZSTD) third_party/zstd/lib/zstd.h: | ensure-zstd

$(DICT_BUILDER_ZSTD):
	$(MAKE) -C third_party/zstd/lib LIB_SRCDIR=. libzstd.a

kernel_dict_builder: $(DICT_BUILDER_ZSTD) gen_kernel
	$(CXX) -std=c++14 -O2 $(ZSTD_BUILD_DEFINE) -Isrc -Ithird_party/zstd/lib -o tools/kernel_dict_builder \
	    tools/kernel_dict_builder.cpp src/dictionary/dictionary_parser.cpp \
	    src/dictionary/kernel_dictionary_builder.cpp src/dictionary/kernel_dictionary.cpp $(DICT_BUILDER_ZSTD)

help:
	$(ECHO) "  make all   [TARGET=hw|hw_emu|sw_emu] [PLATFORM=<platform>]"
	$(ECHO) "             [ZSTD_MODE=plain|dictionary] [LZ_SETS='(n,k)']"
	$(ECHO) "  make build   Build the xclbin"
	$(ECHO) "  make connectivity_template   Create manual_connectivity.ini for the selected mode and layout"
	$(ECHO) "  make build CONNECTIVITY_FILE=manual_connectivity.ini   Link with a manual port map"
	$(ECHO) "  make host    Build the host executable"
	$(ECHO) "  make hls     Compile through HLS"
	$(ECHO) "  make run     Build and run the host"
	$(ECHO) "  make clean     Remove the selected host executable and emulation config"
	$(ECHO) "  make cleanall  Remove all SpaceZ build variants in this directory"
