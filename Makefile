
# WebUSB and WebAssembly RTL-SDR Example
# Copyright 2019 Ahmet Inan <inan@aicodix.de>

DSP ?= $(HOME)/dsp
CODE ?= $(HOME)/code

CXXFLAGS = -ffreestanding -fvisibility=hidden --target=wasm32 -mbulk-memory
LDFLAGS = -nostdlib -Wl,--export-dynamic,--export=__wasm_call_ctors

CXXFLAGS += -std=c++17 -W -Wall -O3 -ffast-math -fno-exceptions -fno-rtti
CXXFLAGS += -Iquirks -I$(DSP) -I$(CODE)

webfm.wasm: webfm.cc webfm.hh quirks.hh quirks/initializer_list
	clang++ $(CXXFLAGS) $(LDFLAGS) -o webfm.wasm webfm.cc

.PHONY: check

check:
	node check_version.mjs
