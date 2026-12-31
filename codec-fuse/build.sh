#!/usr/bin/env bash
# Build the CMP 50HX NVDEC0/NVENC0 + RT/TTU fuse-shadow second-stage EFI.
#
# Requires gnu-efi on Ubuntu/Debian:
#   sudo apt-get install build-essential gnu-efi
#
# This application is not a standalone unlocker.  It must run after an NVUU
# RC6 / all-gates pre-OS loader on the same boot (see README.md), because that
# loader opens FLOORSWEEP_PLM/PMGR gates and leaves EN_SW_OVERRIDE=1 on every
# CMP 50HX.  The app clears OPT_NVDEC_DISABLE/OPT_NVENC_DISABLE, verifies
# readback and STATUS, then (only after codec success on the same card)
# verifies the RT preconditions, writes OPT_SM_TTU_EN=1, verifies readback,
# leaves the values for the OS driver, and chainloads Ubuntu's shim.
set -euo pipefail
cd "$(dirname "$0")"

EFI_INC="${EFI_INC:-/usr/include/efi}"
EFI_LIB="${EFI_LIB:-/usr/lib}"
if [ ! -d "$EFI_INC" ]; then
    echo "gnu-efi headers not found at $EFI_INC (install gnu-efi)" >&2
    exit 1
fi

gcc -c -O2 -fno-stack-protector -fpic -ffreestanding \
    -fno-asynchronous-unwind-tables -fno-unwind-tables \
    -fshort-wchar -mno-red-zone -maccumulate-outgoing-args \
    -fno-builtin -fno-strict-aliasing -Wall -Wextra -Werror \
    -I "$EFI_INC" -I "$EFI_INC/x86_64" -I . \
    -DGNU_EFI_USE_MS_ABI -o codec_clear_efi.o codec_clear_efi.c

ld -nostdlib -znocombreloc -T "$EFI_LIB/elf_x86_64_efi.lds" -shared -Bsymbolic \
    "$EFI_LIB/crt0-efi-x86_64.o" codec_clear_efi.o \
    -L"$EFI_LIB" -lgnuefi -lefi -o codec_clear_efi.so

objcopy -j .text -j .sdata -j .data -j .rodata -j .dynamic -j .dynsym \
    -j .reloc -j .rel -j .rela -j .rel.* -j .rela.* \
    -O efi-app-x86_64 codec_clear_efi.so 50HXCODEC.EFI

ls -l 50HXCODEC.EFI
sha256sum 50HXCODEC.EFI
echo BUILD_OK
