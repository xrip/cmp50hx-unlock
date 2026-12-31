# CMP 50HX NVDEC/NVENC + RT/TTU second-stage EFI

Production-verified pre-OS activation of `NVDEC0`, `NVENC0`, and the RT/TTU
engines on CMP 50HX (`10de:1e09`). This directory contains the source, build
script, verifier, guard test, and operator instructions for the second UEFI
stage that runs after an NVUU all-gates loader.

The top-level `install.sh` in this repository installs the patched Linux stack
and does not provision NVUU or edit `tx.ini`. Set up NVUU RC6 all-gates as
described in the [main README](../README.md), then install this stage manually
as described below.

The stage clears `OPT_NVDEC_DISABLE` (`0x21378`) from `0x7` to `0x6` and
`OPT_NVENC_DISABLE` (`0x21414`) from `0x3` to `0x0` on every detected card,
validates exact readback (`6/0`) and status (`6/2`), and only after that codec
guard succeeds on the same card enables the RT/TTU fuse-shadow bit
`OPT_SM_TTU_EN` (`0x21168`, bit 0) = `1`. The RT write is fail-closed and is
rolled back if its readback is not `1`. The stage then leaves the values for
the OS driver and chainloads `\EFI\ubuntu\shimx64.efi`. It performs no OTP
burn, no VBIOS flash, and no `FUSE_WDATA`/`CMD_WRITE` access. The changes are
volatile and are re-applied by the boot chain on every boot.

Full codec mechanism, register table, benchmark results and limits:
[`../docs/NVDEC_NVENC_UNLOCK.md`](../docs/NVDEC_NVENC_UNLOCK.md).
Full RT mechanism, guard, validation, benchmarks and limits:
[`../docs/RT_UNLOCK.md`](../docs/RT_UNLOCK.md).

## Prerequisites

- A working NVUU v2.3.0-rc6 TU10x all-gates installation with
  `tpc_unlock = all-off` and `quadro = false` in its ESP `tx.ini`. The
  all-gates loader must perform the Row-0/1 fuse re-sense
  (`DEBUGCTRL |= 0x20`, `FUSE_CTRL = 3`) and leave `EN_SW_OVERRIDE=1`,
  `FUSE_WDATA=0`, `FLOORSWEEP_PLM=0xffffffff`, `DEBUGCTRL_PLM` bit 4 open, and
  PMGR gates `E5C4/E2B0/E2B4=0xffffffff` on each CMP 50HX. Without those
  conditions the codec and RT guards skip the writes instead of failing
  unsafely.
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
gnu-efi 3.0.13 produced 58,486 bytes with SHA-256
`1e63be8a8406872f5b0aac7993ed7b82ce33026e6db8882bf3742d0defcdbe80`;
other toolchains can produce a different binary hash from the same source.
The guard logic can be tested on the host without UEFI:

```bash
gcc -O2 -Wall -Wextra -Werror -o /tmp/test_rt_shadow_logic \
    test_rt_shadow_logic.c
/tmp/test_rt_shadow_logic
```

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

   The resulting chain is NVUU -> codec+RT EFI -> Ubuntu shim. Preserve
   `i_know_what_i_am_doing`, `output`, `tpc_unlock` and `quadro`.

4. Reboot (`sudo reboot`) so the next NVUU run invokes the combined stage,
   then verify:

   ```bash
   cd ..
   sudo bash codec-fuse/verify.sh --functional
   sudo bash tools/rt-bench/verify.sh
   ```

   When the repository was installed under `/opt/cmp50hx-unlock`, the same
   verifiers are `/opt/cmp50hx-unlock/codec-fuse/verify.sh` and
   `/opt/cmp50hx-unlock/tools/rt-bench/verify.sh`.

## Verify

`verify.sh` checks the `chain_target`, the fresh codec and RT logs
(`BOOT_EPOCH` must be within 300 seconds of the current boot time) — one
`RESULT PASS` and one `RT RESULT PASS` per card, with no `FAIL`/`SKIP` and a
matching `cards processed` — each card's gate and fuse/status registers
(`NVDEC=6/6`, `NVENC=0/2`, `OPT_SM_TTU_EN=1`), and the live `NVDEC0` window.
With `--functional` it also runs `h264_nvenc`, `hevc_nvenc`, `h264_cuvid`, and
`hevc_cuvid` on every GPU selected by UUID. It exits non-zero on any failure.

`tools/rt-bench/verify.sh` runs the headless Vulkan control, ray-query, and
stress tests on every CMP 50HX; it needs `gcc`, Vulkan headers and
`glslangValidator`. `verify.sh` reports that the second stage is disabled and
exits non-zero if `chain_target` points at the Ubuntu shim.

## Disable the codec+RT stage

Restore the pre-codec configuration and reboot:

```bash
sudo cp -a /boot/efi/tx.ini.bak-pre-codec /boot/efi/tx.ini
sudo reboot
```

NVUU, TPC and the rest of the Linux stack remain configured, but NVUU calls
the original shim target again, so neither codecs nor RT are activated.
Restoring `tx.ini.bak-pre-codec` is preferred; if the file was not kept, set
`chain_target` back to the prior shim path and keep `tpc_unlock = all-off` and
`quadro = false`.

## Files

- `codec_clear_efi.c` — UEFI second stage (PCI scan, register verification,
  codec fuse-shadow write, RT guard/write, separate logs, shim chainload).
- `rt_shadow_logic.h` — pure RT guard, readback, and boot-epoch helpers shared
  with the host test.
- `test_rt_shadow_logic.c` — host test: 12 guard/readback cases, 2 extras, and
  EFI_TIME-to-Unix-epoch/freshness checks.
- `build.sh` — gnu-efi build (`-Wall -Wextra -Werror`).
- `verify.sh` — read-only production verifier with optional FFmpeg tests.
- `../tools/rt-bench/` — headless Vulkan RT functional probe/microbenchmark
  and Blender Benchmark automation.
- `../docs/NVDEC_NVENC_UNLOCK.md` — codec mechanism, evidence, benchmark and limits.
- `../docs/RT_UNLOCK.md` — RT mechanism, guard, evidence, benchmarks and limits.

## Limits

- Requires the NVUU all-gates stage (including its Row-0/1 re-sense) in the
  same boot; it is not standalone.
- TU102 contains one NVDEC and one NVENC, and both are enabled; NVDEC1/2 and
  NVENC1 do not exist. Clearing every disable bit before boot yields no
  additional RM engines.
- Only `10de:1e09` is targeted; other boards are not validated.
- x86_64 UEFI, legacy CF8/CFC PCI access, BAR0 below 4 GiB.
- Ubuntu shim path is hard-coded. Other distributions need a source change.
- Linux was tested; Windows driver/application behavior was not.
- Fuse changes are volatile and disappear on power loss.
- RT execution is enabled; display output, additional SMs, and memory changes
  are not made by this stage.
