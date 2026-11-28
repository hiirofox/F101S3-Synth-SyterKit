export CROSS_COMPILE="$PWD/toolchains/Xuantie-900-gcc-elf-newlib-x86_64-V3.2.0/bin/riscv64-unknown-elf-"
#${CROSS_COMPILE}gcc --version
make O=out CROSS_COMPILE="$CROSS_COMPILE" yuzukineko_rv32_sram_defconfig

rm -rf "$PWD/out/build/yuzukineko/app_sram/spinor-boot"

make O=out CROSS_COMPILE="$CROSS_COMPILE" -j$(nproc) spinor-boot

find out -name "spinor-boot*.bin" -o -name "spinor-boot*.elf"