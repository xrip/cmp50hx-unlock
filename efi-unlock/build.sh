#!/bin/bash
# build.sh — CMP 50HX (TU102) EFI unlock build (Linux host, gnu-efi)
#
# Prerequisites (Ubuntu):
#   sudo apt install build-essential gnu-efi
#
# Output: 50HXUNLK.EFI — deploy to the ESP as \EFI\50HX\50HXUNLK.EFI and put
# a "50HX Unlock" boot entry first in BootOrder (see README.md).
set -euo pipefail
cd "$(dirname "$0")"

# --display: experimental display-probe build. Embeds the 6-gate display
# payload (patch_v67_display_gates.py) instead of the Gen3-only payload
# and writes 50HXUNLK_DISPLAY.EFI. bcdedit firmware entries cannot carry
# LoadOptions, so test builds default the probe at compile time:
# --display = snapshot-only (DISPLAY_SNAP_DEFAULT, zero writes),
# --display-write = write attempt (DISPLAY_PROBE_DEFAULT). Load-option
# tokens `dispprobe`/`dispsnap` still override.
# --codec-rt: production build that opens the six fuse gates, enables NVDEC/
# NVENC and RT/TTU with guarded writes, then closes the gates.
DISPLAY_BUILD=0
CODEC_RT_BUILD=0
DISPLAY_DEF=""
CODEC_RT_DEF=""
DISPLAY_OUT=50HXUNLK_DISPLAY.EFI
if [ "${1:-}" = "--display" ]; then
    DISPLAY_BUILD=1
    DISPLAY_DEF="-DDISPLAY_SNAP_DEFAULT"
elif [ "${1:-}" = "--display-write" ]; then
    DISPLAY_BUILD=1
    DISPLAY_DEF="-DDISPLAY_PROBE_DEFAULT"
    DISPLAY_OUT=50HXUNLK_DISPLAY_WRITE.EFI
elif [ "${1:-}" = "--codec-rt" ]; then
    CODEC_RT_BUILD=1
    CODEC_RT_DEF="-DCODEC_RT_DEFAULT"
fi

EFI_INC="${EFI_INC:-/usr/include/efi}"
EFI_LIB="${EFI_LIB:-/usr/lib}"

if [ ! -d "$EFI_INC" ]; then
    echo "gnu-efi headers not found at $EFI_INC (sudo apt install gnu-efi)" >&2
    exit 1
fi

SRC=unlock50x_v1.c
OBJ=unlock50x_v1.o
OUT=unlock50x_v1.so
EFIOUT=50HXUNLK.EFI
if [ "$DISPLAY_BUILD" = 1 ]; then
    EFIOUT="$DISPLAY_OUT"
fi

echo "=== 1. compile $SRC ==="
gcc -c -O2 -fno-stack-protector -fpic -ffreestanding \
    -fno-asynchronous-unwind-tables -fno-unwind-tables \
    -fshort-wchar -mno-red-zone -maccumulate-outgoing-args \
    -fno-builtin -fno-strict-aliasing -Wno-unused-function \
    -I "$EFI_INC" -I "$EFI_INC/x86_64" \
    $DISPLAY_DEF $CODEC_RT_DEF \
    -DGNU_EFI_USE_MS_ABI -DDIRECT_SEC2 -DRELEASE_BUILD -DVBIOS_DUMP \
    -o "$OBJ" "$SRC"

echo "=== 2. embed blobs ==="
# Debian/Ubuntu gnu-efi archives hold ELF objects, so the whole link is ELF
# (crt0 + elf_x86_64_efi.lds) and the blob objects must be ELF too.
embed() {
  local f="$1" tgt="$2"
  local base="${f//./_}"
  # objcopy derives the symbol name from the FILENAME AS GIVEN, so run it
  # from blobs/ with a bare name; otherwise the symbols carry a "blobs_"
  # prefix, the redefines below become no-ops, and the C externs resolve
  # to zero at runtime (the live 2026-09-10 failure: all payloads were
  # copied from address 0 and every falcon ran zero-filled code).
  ( cd blobs && objcopy --input-target binary --output-target elf64-x86-64 \
      --binary-architecture i386:x86-64 \
      --redefine-sym "_binary_${base}_start=${tgt}" \
      --redefine-sym "_binary_${base}_end=${tgt}_end" \
      --redefine-sym "_binary_${base}_size=${tgt}_size" \
      "$f" "../${tgt}.o" )
  if ! nm "${tgt}.o" | grep -qE "^[0-9a-f]+ [A-Za-z] ${tgt}$"; then
    echo "  EMBED FAILED for $f (symbol ${tgt} not defined)" >&2
    exit 1
  fi
  echo "  embedded $f -> ${tgt}"
}
# Gen3 gates payload: insert DEBUGCTRL_PLM + XP3G_PLM0 writer blocks into
# the V67 chain (see patch_v67_gen3_gates.py). The generated file is a
# build artifact in blobs/ (gitignored via .gitignore there if present;
# never commit it over the stock v67_payload.bin).
if [ "$DISPLAY_BUILD" = 1 ]; then
    # Display-gates payload: Gen3 blocks + FLOORSWEEP_PLM + 3 PMGR gates
    # (see patch_v67_display_gates.py). Experimental; used only by the
    # opt-in `dispprobe` load option in unlock50x_v1.c.
    python3 patch_v67_display_gates.py blobs/v67_payload.bin blobs/v67_payload_display.bin
    embed v67_payload_display.bin v67_payload_bin
elif [ "$CODEC_RT_BUILD" = 1 ]; then
    # The codec+RT stage needs the same six pre-OS fuse gates as the
    # display probe, but it closes those gates after its guarded writes.
    python3 patch_v67_display_gates.py blobs/v67_payload.bin blobs/v67_payload_display.bin
    embed v67_payload_display.bin v67_payload_bin
else
    python3 patch_v67_gen3_gates.py blobs/v67_payload.bin blobs/v67_payload_gen3.bin
    embed v67_payload_gen3.bin    v67_payload_bin
fi
embed booter_ucode_dbg.bin    booter_ucode_dbg
embed booter_ucode_prod.bin   booter_ucode_prod
embed gsp_rm_boot_dbg.bin     gsp_rm_boot_dbg
embed fwsec_50hx_prod.bin     fwsec_50hx_prod_bin
embed fwsec_50hx_dbg.bin      fwsec_50hx_dbg_bin
embed sec2_ucode_vbios_49.bin sec2_ucode_vbios_49
embed sec2_ucode_vbios_89.bin sec2_ucode_vbios_89
embed bl_gsp_tu102.bin        gsp_bl_tu102

OBJS="$OBJ v67_payload_bin.o booter_ucode_dbg.o booter_ucode_prod.o \
gsp_rm_boot_dbg.o fwsec_50hx_prod_bin.o fwsec_50hx_dbg_bin.o \
sec2_ucode_vbios_49.o sec2_ucode_vbios_89.o gsp_bl_tu102.o"

echo "=== 3. link ==="
ld -nostdlib -znocombreloc -T "$EFI_LIB/elf_x86_64_efi.lds" -shared -Bsymbolic \
    "$EFI_LIB/crt0-efi-x86_64.o" $OBJS \
    -L"$EFI_LIB" -lgnuefi -lefi -o "$OUT" 2>&1 | tail -12

if [ ! -f "$OUT" ]; then
    echo "link failed" >&2
    exit 1
fi

echo "=== 4. convert ==="
objcopy -j .text -j .sdata -j .data -j .rodata -j .dynamic -j .dynsym \
    -j .reloc -j .rel -j .rela -j .rel.* -j .rela.* \
    -O efi-app-x86_64 "$OUT" "$EFIOUT" 2>&1 | tail -4
ls -la "$EFIOUT" && sha256sum "$EFIOUT" && echo BUILD_OK
