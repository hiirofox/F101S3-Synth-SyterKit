# Build the bare-metal synthesizer object with the local C907 LLVM toolchain.
.DEFAULT_GOAL := all
.DELETE_ON_ERROR:

SDK_ROOT := $(abspath ..)
LLVM_ROOT ?= $(SDK_ROOT)/toolchains/XuanTie-C907-LLVM-ELF/install
XUANTIE_ROOT ?= $(SDK_ROOT)/toolchains/Xuantie-900-gcc-elf-newlib-x86_64-V3.2.0

CXX := $(LLVM_ROOT)/bin/clang++
SYSROOT := $(XUANTIE_ROOT)/riscv64-unknown-elf
LIBSTDCXX_INCLUDE := $(SYSROOT)/include/c++/14.1.1
LIBSTDCXX_ILP32 := $(LIBSTDCXX_INCLUDE)/riscv64-unknown-elf/rv32imac/ilp32

TARGET_FLAGS := --target=riscv32-unknown-elf -mcpu=c907fdv-rv32 -mabi=ilp32
HEADER_FLAGS := --sysroot="$(SYSROOT)" -nostdinc++ \
	-isystem "$(LIBSTDCXX_INCLUDE)" -isystem "$(LIBSTDCXX_ILP32)"
SYNTH_CXXFLAGS := -std=gnu++2a -ffreestanding -fno-exceptions -O3 \
	-fvectorize -fslp-vectorize

.PHONY: all clean
SYNTH_SOURCE := $(abspath SynthApp.cpp)
SYNTH_OBJ ?= SynthApp.o
SYNTH_DEP := $(SYNTH_OBJ:.o=.d)

all: $(SYNTH_OBJ)

$(SYNTH_OBJ): $(SYNTH_SOURCE) Makefile
	@mkdir -p "$(dir $@)"
	"$(CXX)" $(TARGET_FLAGS) $(HEADER_FLAGS) $(CPPFLAGS) $(SYNTH_CXXFLAGS) \
		$(CXXFLAGS) -MMD -MP -c "$<" -o "$@"

clean:
	$(RM) "$(SYNTH_OBJ)" "$(SYNTH_DEP)"

-include $(SYNTH_DEP)
