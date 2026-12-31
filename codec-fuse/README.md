# CMP 50HX NVDEC/NVENC second-stage EFI

Production-verified pre-OS activation of `NVDEC0` and `NVENC0` on CMP 50HX
(`10de:1e09`). This directory contains the source, build script, verifier and
operator instructions for the second UEFI stage that runs after an NVUU
all-gates loader.

The top-level `install.sh` in this repository installs the patched Linux stack
and does not provision NVUU or edit `tx.ini`. Set up NVUU RC6 all-gates as
described in the [main README](../README.md), then install this stage manually
as described below.

The stage clears `OPT_NVDEC_DISABLE` (`0x21378`) from `0x7` to `0x6` and
`OPT_NVENC_DISABLE` (`0x21414`) from `0x3` to `0x0` on every detected card,
validates exact readback (`6/0`) and status (`6/2`), leaves the values for the
OS driver, and chainloads `\EFI\ubuntu\shimx64.efi`. It performs no OTP burn,
no VBIOS flash, and no `FUSE_WDATA`/`CMD_WRITE` access. The change is volatile
and is re-applied by the boot chain on every boot.

Full mechanism, register table, benchmark results, audit notes, and limits:
[`../docs/NVDEC_NVENC_UNLOCK.md`](../docs/NVDEC_NVENC_UNLOCK.md).

## Prerequisites

- A working NVUU v2.3.0-rc6 TU10x all-gates installation with
  `tpc_unlock = all-off` and `quadro = false` in its ESP `tx.ini`. The
  all-gates loader must leave `EN_SW_OVERRIDE=1`, `FUSE_WDATA=0`,
  `FLOORSWEEP_PLM=0xffffffff`, and PMGR gates `E5C4/E2B0/E2B4=0xffffffff` on
  each CMP 50HX.
- Ubuntu shim at `\EFI\ubuntu\shimx64.efi` on the same ESP (the path is
  hard-coded in the source).
- `gnu-efi` and a C toolchain to build (`sudo apt-get install build-essential gnu-efi`).
- Secure Boot off or a trusted way to execute the second-stage EFI.
- Root on the target Linux host for installation and BAR0 verification.

For multi-GPU hosts the complete NVUU `tx.ini` chain settings are:

```ini
tpc_unlock = all-off
quadro = false
chain_target = \EFI\50HX\50HXUNLK-CODEC.EFI
```

## Build

From a source checkout or the unpacked repository under
`/opt/cmp50hx-unlock`:

```bash
cd codec-fuse
sudo apt-get install build-essential gnu-efi
./build.sh
```

The build creates `50HXCODEC.EFI`. The reference build with Ubuntu 22.04
gnu-efi 3.0.13 produced `0239f2873dae755a1b145afd2be1b040616bc132d2e2951ade99e6e49afeaa22`;
other toolchains can produce a different binary hash from the same source.

The top-level `install.sh` does not build or deploy this EFI automatically.

## Install after NVUU

1. Install and verify NVUU RC6 TU10x all-gates first. Its `tx.ini` must contain
   `tpc_unlock = all-off` and `quadro = false`.
2. Build `50HXCODEC.EFI` as shown above and copy it to the ESP:

   ```bash
   sudo install -m 0644 codec-fuse/50HXCODEC.EFI \
     /boot/efi/EFI/50HX/50HXUNLK-CODEC.EFI
   ```

3. Save the pre-codec `tx.ini` once, then set `chain_target` in
   `/boot/efi/tx.ini` to `\EFI\50HX\50HXUNLK-CODEC.EFI`, keeping the other
   keys and CRLF line endings:

   ```bash
   sudo cp -a /boot/efi/tx.ini /boot/efi/tx.ini.bak-pre-codec
   ```

   The resulting chain is NVUU -> codec EFI -> Ubuntu shim. Preserve
   `i_know_what_i_am_doing`, `output`, `tpc_unlock` and `quadro`.

4. Reboot (`sudo reboot`) so the next NVUU run invokes the codec stage, then
   verify:

   ```bash
   cd ..
   sudo bash codec-fuse/verify.sh --functional
   ```

   When the repository was installed under `/opt/cmp50hx-unlock`, the same
   verifier is `/opt/cmp50hx-unlock/codec-fuse/verify.sh`.

## Verify

`verify.sh` checks the `chain_target`, the fresh codec log (one `RESULT PASS`
per card, no FAIL/SKIP, matching `cards processed`), each card's gate and
fuse/status registers (`NVDEC=6/6`, `NVENC=0/2`), and the live `NVDEC0`
window. With `--functional` it also runs `h264_nvenc`, `hevc_nvenc`,
`h264_cuvid`, and `hevc_cuvid` on every GPU selected by UUID. It exits
non-zero on any failure.

## Disable the codec stage

Restore the pre-codec configuration and reboot:

```bash
sudo cp -a /boot/efi/tx.ini.bak-pre-codec /boot/efi/tx.ini
sudo reboot
```

NVUU, TPC and the rest of the Linux stack remain configured, but NVUU calls
the original shim target again. Restoring `tx.ini.bak-pre-codec` is preferred;
if the file was not kept, set `chain_target` back to the prior shim path and
keep `tpc_unlock = all-off` and `quadro = false`.

## Files

- `codec_clear_efi.c` — UEFI second stage (PCI scan, register verification,
  fuse-shadow write, log, shim chainload).
- `build.sh` — gnu-efi build (`-Wall -Wextra -Werror`).
- `verify.sh` — read-only production verifier with optional FFmpeg tests.
- `../docs/NVDEC_NVENC_UNLOCK.md` — mechanism, evidence, benchmark and limits.

## Limits

- Requires the NVUU all-gates stage in the same boot; it is not standalone.
- TU102 contains one NVDEC and one NVENC, and both are enabled; NVDEC1/2 and
  NVENC1 do not exist. Clearing every disable bit to `NVDEC=0`, `NVENC=0`
  before boot still yields status `6/2` and no additional RM engines.
- Only `10de:1e09` is targeted; other boards are not validated.
- x86_64 UEFI, legacy CF8/CFC PCI access, BAR0 below 4 GiB.
- Ubuntu shim path is hard-coded. Other distributions need a source change.
- Linux was tested; Windows driver/application behavior was not.
- Fuse changes are volatile and disappear on power loss.
- No display, RT, extra SM, or memory changes are made by this stage.
