
# WebUSB and WebAssembly RTL-SDR Example
# Copyright 2019 Ahmet Inan <inan@aicodix.de>

DSP ?= $(HOME)/dsp

CXXFLAGS = -ffreestanding -fvisibility=hidden --target=wasm32
LDFLAGS = -nostdlib -Wl,--allow-undefined,--export-dynamic,--export=__wasm_call_ctors

CXXFLAGS += -std=c++11 -W -Wall -O3 -ffast-math -fno-exceptions -fno-rtti
CXXFLAGS += -I$(DSP)

webfm.wasm: webfm.cc webfm.hh quirks.hh
	clang++ $(CXXFLAGS) $(LDFLAGS) -o webfm.wasm webfm.cc

.PHONY: check

check:
	node check_version.mjs
