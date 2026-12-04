# Build the bare-metal synthesizer object with the local C907 LLVM toolchain.
.DEFAULT_GOAL := all
.DELETE_ON_ERROR:

SDK_ROOT := $(abspath ..)
LLVM_ROOT ?= $(SDK_ROOT)/toolchains/XuanTie-C907-LLVM-ELF/install
XUANTIE_ROOT ?= $(SDK_ROOT)/toolchains/Xuantie-900-gcc-elf-newlib-x86_64-V3.2.0

LLVM_CC := $(LLVM_ROOT)/bin/clang
CXX := $(LLVM_ROOT)/bin/clang++
LLVM_LD := $(LLVM_ROOT)/bin/ld.lld
XUANTIE_GCC := $(XUANTIE_ROOT)/bin/riscv64-unknown-elf-gcc
SYSROOT := $(XUANTIE_ROOT)/riscv64-unknown-elf
LIBSTDCXX_INCLUDE := $(SYSROOT)/include/c++/14.1.1
LIBSTDCXX_ILP32 := $(LIBSTDCXX_INCLUDE)/riscv64-unknown-elf/rv32imac/ilp32

TARGET_FLAGS := --target=riscv32-unknown-elf -mcpu=c907fdv-rv32 -mabi=ilp32
MULTILIB_FLAGS := -march=rv32imac -mabi=ilp32
LIBM := $(shell "$(XUANTIE_GCC)" $(MULTILIB_FLAGS) -print-file-name=libm.a)

# Use newlib's C headers through the libstdc++ compatibility wrappers.
HEADER_FLAGS := --sysroot="$(SYSROOT)" -nostdinc++ \
	-isystem "$(LIBSTDCXX_INCLUDE)" -isystem "$(LIBSTDCXX_ILP32)" \
	-D_GLIBCXX_INCLUDE_NEXT_C_HEADERS \
	-idirafter "$(SDK_ROOT)/include" -idirafter "$(SDK_ROOT)/arch/riscv/include"
SYNTH_CXXFLAGS := -std=gnu++2a -ffreestanding -fno-exceptions -O3 \
	-fvectorize -fslp-vectorize -fno-rtti -flto

.PHONY: all clean
SYNTH_SOURCE := $(abspath SynthApp.cpp)
SYNTH_OBJ ?= SynthApp.o
SYNTH_COMPILED_OBJ := $(SYNTH_OBJ:.o=.compile.o)
SYNTH_DEP := $(SYNTH_OBJ:.o=.d)
MMAP_SOURCES := BaremmapTest.c SynthAppFatFs.c baremmap/baremmap.c \
	baremmap/mmap_driver_aw_f101.c baremmap/aw_f101_trap.S
MMAP_INPUTS := $(MMAP_SOURCES) BaremmapTest.h SynthAppFatFs.h $(wildcard baremmap/*.h) \
	$(SDK_ROOT)/lib/fatfs/ff.c $(SDK_ROOT)/include/lib/fatfs/ffconf.h
MMAP_OBJECTS := $(foreach source,$(MMAP_SOURCES),$(SYNTH_OBJ:.o=).$(notdir $(source)).o)
# SyterKit's freestanding stdint.h omits these standard integer macros.
MMAP_OPT ?= -Os
MMAP_FLAGS := $(KBUILD_CPPFLAGS) $(KBUILD_CFLAGS) $(MMAP_OPT) -g \
	-DSIZE_MAX=__SIZE_MAX__ -DUINTPTR_MAX=__UINTPTR_MAX__ \
	-DUINT32_MAX=__UINT32_MAX__ -DUINT64_MAX=__UINT64_MAX__ '-DUINT64_C(x)=__UINT64_C(x)'

COREMARK_SOURCES := coremark/core_list_join.c coremark/core_main.c \
	coremark/core_matrix.c coremark/core_state.c coremark/core_util.c \
	coremark/barebones/core_portme.c
COREMARK_INPUTS := $(COREMARK_SOURCES) coremark/coremark.h coremark/barebones/core_portme.h
COREMARK_PREFIX := $(SYNTH_OBJ:.o=).coremark.
COREMARK_OBJECTS := $(addprefix $(COREMARK_PREFIX),$(notdir $(COREMARK_SOURCES:.c=.o)))
COREMARK_FLAGS := $(TARGET_FLAGS) -std=gnu11 -ffreestanding -O3 -fvectorize -fslp-vectorize
COREMARK_CPPFLAGS := --sysroot="$(SYSROOT)" -Icoremark -Icoremark/barebones \
	-DPERFORMANCE_RUN=1 -DITERATIONS=0 '-DCOMPILER_FLAGS="$(COREMARK_FLAGS)"'

all: $(SYNTH_OBJ)

# Lower Clang LTO bitcode to a relocatable ELF here. The SDK still links the
# firmware with GCC, resolving compiler helpers at the final link.
$(SYNTH_OBJ): $(SYNTH_COMPILED_OBJ) $(MMAP_OBJECTS) $(COREMARK_OBJECTS) $(LIBM)
	@test -x "$(LLVM_LD)" || { echo "Missing C907 LTO linker: $(LLVM_LD)" >&2; exit 1; }
	"$(LLVM_LD)" -m elf32lriscv -r --lto-O3 -o "$@" $^
	@printf '%s: %s\n' "$@" '$(abspath $(MMAP_INPUTS) $(COREMARK_INPUTS))' > "$(SYNTH_DEP)"

$(SYNTH_COMPILED_OBJ): $(SYNTH_SOURCE) Makefile
	@mkdir -p "$(dir $@)"
	"$(CXX)" $(TARGET_FLAGS) $(HEADER_FLAGS) $(CPPFLAGS) $(SYNTH_CXXFLAGS) \
		$(CXXFLAGS) -MMD -MP -c "$<" -o "$@"

define compile_mmap
$(SYNTH_OBJ:.o=).$(notdir $(1)).o: $(1) Makefile
	@mkdir -p "$$(dir $$@)"
	"$(XUANTIE_GCC)" $(MMAP_FLAGS) -Wall -Wextra -MMD -MP -c "$$<" -o "$$@"
endef
$(foreach source,$(MMAP_SOURCES),$(eval $(call compile_mmap,$(source))))

$(COREMARK_PREFIX)core_main.o: private COREMARK_ENTRY := -Dmain=coremark_main

$(COREMARK_PREFIX)%.o: coremark/%.c Makefile
	@mkdir -p "$(dir $@)"
	"$(LLVM_CC)" $(COREMARK_CPPFLAGS) $(COREMARK_FLAGS) $(COREMARK_ENTRY) -MMD -MP -c "$<" -o "$@"

$(COREMARK_PREFIX)core_portme.o: coremark/barebones/core_portme.c Makefile
	@mkdir -p "$(dir $@)"
	"$(LLVM_CC)" $(COREMARK_CPPFLAGS) $(COREMARK_FLAGS) -MMD -MP -c "$<" -o "$@"

clean:
	$(RM) "$(SYNTH_OBJ)" "$(SYNTH_COMPILED_OBJ)" "$(SYNTH_DEP)" \
		$(SYNTH_COMPILED_OBJ:.o=.d) $(MMAP_OBJECTS) $(MMAP_OBJECTS:.o=.d) \
		$(COREMARK_OBJECTS) $(COREMARK_OBJECTS:.o=.d)

-include $(SYNTH_COMPILED_OBJ:.o=.d) $(MMAP_OBJECTS:.o=.d) $(COREMARK_OBJECTS:.o=.d)
