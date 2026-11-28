#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
export CROSS_COMPILE="${CROSS_COMPILE:-$PWD/toolchains/Xuantie-900-gcc-elf-newlib-x86_64-V3.2.0/bin/riscv64-unknown-elf-}"
jobs=${JOBS:-$(nproc)}

make O=out yuzukineko_rv32_sram_defconfig
make O=out -j"$jobs" flash-boot

app_out=out/synthapp-psram
make O="$app_out" yuzukineko_rv32_synthapp_defconfig
make O="$app_out" -j"$jobs" synthapp

payload="$app_out/build/yuzukineko/app_dram/synthapp/synthapp_dram"
python3 SynthApp/pack_fard.py \
    --spl out/build/yuzukineko/app_sram/flash-boot/flash-boot_spi.bin \
    --elf "$payload.elf" --payload "$payload.bin" \
    --fard out/SynthApp.fard.bin --flash out/yuzukineko-synthapp-flash.bin
