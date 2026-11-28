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

# Compile the synthesizer with its own Clang toolchain for this app only.
ifeq ($(notdir $(firstword $(MAKEFILE_LIST))):$(app),Makefile.app:spinor-boot)
.DEFAULT_GOAL := all

spinor-boot-y += SynthApp.o

synth_dir := $(srctree)/SynthApp
synth_inputs := $(synth_dir)/Makefile $(wildcard $(synth_dir)/*.cpp $(synth_dir)/*.h)

CFLAGS_main.o += -I$(synth_dir)

$(out)/SynthApp.o: $(synth_inputs)
	+$(MAKE) -C "$(synth_dir)" SynthApp.o
	@mkdir -p "$(dir $@)"
	@cp "$(synth_dir)/SynthApp.o" "$@"
endif
