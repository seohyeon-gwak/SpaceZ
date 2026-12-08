DEBUG := no

ifeq ($(DEBUG), yes)
VPP_LDFLAGS += --dk list_ports
endif

ifneq ($(TARGET), hw)
VPP_FLAGS += -g
endif

KERNEL_FREQ ?= 300
KERNEL_FREQ_FLAGS = $(if $(strip $(KERNEL_FREQ)),--kernel_frequency $(KERNEL_FREQ))

ifeq ($(PLATFORM),)
ifneq ($(DEVICE),)
$(warning WARNING: DEVICE is deprecated in make command. Please use PLATFORM instead)
PLATFORM := $(DEVICE)
endif
endif

PLATFORM_ARG := $(call build_quote,$(PLATFORM))
XSA := $(shell python3 -c 'import re, sys; p = sys.argv[1]; \
    valid = re.fullmatch(r"(?:/?(?:[A-Za-z0-9_.+ -]+/)*[A-Za-z0-9_][A-Za-z0-9_.+-]*\.xpfm|[A-Za-z0-9_][A-Za-z0-9_.+-]*)", p); \
    print(re.sub(r"\.xpfm$$", "", p.rsplit("/", 1)[-1]) if valid and not p.startswith(("-", " ")) else "")' $(PLATFORM_ARG))
ifeq ($(XSA),)
$(error Invalid PLATFORM. Use a platform name or .xpfm path with spaces only in directory names)
endif

ifneq ($(filter %.xpfm,$(lastword $(PLATFORM))),)
PLATFORM_DIGEST := $(shell python3 -c 'import hashlib,os,pathlib,sys; \
    p = pathlib.Path(sys.argv[1]).resolve(); \
    print(hashlib.sha256(os.fsencode(p) + b"\0" + p.read_bytes()).hexdigest())' $(PLATFORM_ARG) 2>/dev/null)
ifeq ($(PLATFORM_DIGEST),)
$(error Cannot read PLATFORM file: $(PLATFORM))
endif
endif

check-vitis:
ifndef XILINX_VITIS
	$(error XILINX_VITIS variable is not set, please set correctly using "source <Vitis_install_path>/Vitis/<Version>/settings64.sh" and rerun)
endif

check-xrt:
ifndef XILINX_XRT
	$(error XILINX_XRT variable is not set, please set correctly using "source /opt/xilinx/xrt/setup.sh" and rerun)
endif

check-device:
	@set -eu; \
	inallowlist=False; \
	inblocklist=False; \
	if [ "$(PLATFORM_ALLOWLIST)" = "" ]; \
	    then inallowlist=True; \
	fi; \
	for dev in $(PLATFORM_ALLOWLIST); \
	    do if [[ $$(echo $(PLATFORM_ARG) | grep $$dev) != "" ]]; \
	    then inallowlist=True; fi; \
	done ;\
	for dev in $(PLATFORM_BLOCKLIST); \
	    do if [[ $$(echo $(PLATFORM_ARG) | grep $$dev) != "" ]]; \
	    then inblocklist=True; fi; \
	done ;\
	if [[ $$inblocklist == True ]]; \
	    then echo "[ERROR]: This example is not supported for $(PLATFORM)."; exit 1;\
	fi; \
	if [[ $$inallowlist == False ]]; \
	    then echo "[Warning]: The platform $(PLATFORM) not in allowlist."; \
	fi;

check-platform:
ifndef PLATFORM
	$(error PLATFORM not set. Please set the PLATFORM properly and rerun. Run "make help" for more details.)
endif

check:
	$(ECHO) "WARNING: \"make check\" is a deprecated command. Please use \"make run\" instead"
	make run

exe:
	$(ECHO) "WARNING: \"make exe\" is a deprecated command. Please use \"make host\" instead"
	make host

ECHO:= @echo
