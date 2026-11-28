# SPDX-License-Identifier: GPL-2.0+
include $(srctree)/boards/Makefile.common
apps-sram-y := app

ifeq ($(CONFIG_ARCH_RISCV32)$(CONFIG_DRIVER_PSRAM),yy)
apps-sram-y += spinor-boot
apps-sram-y += spinor-boot-rv64i
apps-sram-y += usb-boot
apps-sram-y += flash-boot
apps-sram-y += xip-boot
endif

rust-apps-sram-$(CONFIG_RUST_FFI) += app-rs
apps-sram-$(CONFIG_DRIVER_PLIC) += intc_test
apps-sram-$(CONFIG_DRIVER_USB) += usb_test
apps-sram-$(CONFIG_DRIVER_MMC) += sd_test
# the display test keeps its frame buffer and stack in the PSRAM
ifeq ($(CONFIG_DRIVER_DISPLAY)$(CONFIG_DRIVER_PSRAM),yy)
apps-sram-y += disp_test
endif
apps-dram-$(CONFIG_DRIVER_DISPLAY) += disp_test

obj-$(CONFIG_ARCH_BOOT) += arch_boot/arch_boot.o

ifeq ($(CONFIG_ARCH_RISCV32)$(CONFIG_DRIVER_PSRAM),yy)
apps-dram-y += synthapp

synthapp_multilib := -march=rv32imac -mabi=ilp32
synthapp-image-libs = $(foreach lib,libc.a libnosys.a,$(shell $(CC) $(synthapp_multilib) -print-file-name=$(lib)))
endif

# Only the PSRAM application uses the C++ object.
ifeq ($(notdir $(firstword $(MAKEFILE_LIST))):$(app),Makefile.app:synthapp)
.DEFAULT_GOAL := all
synthapp-y += SynthApp.o newlib.o
# Compile this adapter against the newlib ABI headers, including stddef.h.
$(out)/newlib.o: private KBUILD_CPPFLAGS :=
CFLAGS_newlib.o += -isystem $(shell $(CC) -print-file-name=include) \
	-isystem $(shell $(CC) -print-sysroot)/include
synth_dir := $(srctree)/SynthApp

CFLAGS_main.o += -I$(synth_dir)

$(out)/SynthApp.o: $(synth_dir)/Makefile $(wildcard $(synth_dir)/*.cpp $(synth_dir)/*.h)
	+$(MAKE) -C "$(synth_dir)" SYNTH_OBJ="$@" all
endif
