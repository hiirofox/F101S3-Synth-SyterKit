#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
xuantie_root="$PWD/toolchains/Xuantie-900-gcc-elf-newlib-x86_64-V3.2.0"
llvm_root="$PWD/toolchains/XuanTie-C907-LLVM-ELF/install"
riscv_prefix="$xuantie_root/bin/riscv64-unknown-elf-"
jobs=${JOBS:-$(nproc)}

# Command-line make variables take precedence over inherited toolchain settings.
make_toolchain=(
    "CROSS_COMPILE=$riscv_prefix"
    "CC=${riscv_prefix}gcc"
    "AR=${riscv_prefix}ar"
    "LD=${riscv_prefix}ld"
    "NM=${riscv_prefix}nm"
    "OBJCOPY=${riscv_prefix}objcopy"
    "OBJDUMP=${riscv_prefix}objdump"
    "SIZE=${riscv_prefix}size"
    "XUANTIE_ROOT=$xuantie_root"
    "LLVM_ROOT=$llvm_root"
)

make "${make_toolchain[@]}" O=out yuzukineko_rv32_sram_defconfig
make "${make_toolchain[@]}" O=out -j"$jobs" flash-boot

app_out=out/synthapp-psram
make "${make_toolchain[@]}" O="$app_out" yuzukineko_rv32_synthapp_defconfig
make "${make_toolchain[@]}" O="$app_out" -j"$jobs" synthapp

payload="$app_out/build/yuzukineko/app_dram/synthapp/synthapp_dram"
python3 tools/pack_fard.py \
    --spl out/build/yuzukineko/app_sram/flash-boot/flash-boot_spi.bin \
    --elf "$payload.elf" --payload "$payload.bin" \
    --fard out/SynthApp.fard.bin --flash out/yuzukineko-synthapp-flash.bin
