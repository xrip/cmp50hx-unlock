# CMP 50HX NVDEC/NVENC activation

Status: **production-verified on a three-GPU CMP 50HX host** (all three
`10de:1e09`, Linux, NVIDIA 610.43.03). NVDEC0 and NVENC0 are enabled by a
volatile fuse-shadow write performed by a second-stage UEFI application after
the NVUU all-gates pre-OS loader. The activation is applied on every boot,
survives a normal reboot, and is verified with NVIDIA RM, FFmpeg, and
concurrent encoder load on every GPU.

The implementation, verifier, and documentation live in
[`codec-fuse/`](../codec-fuse/README.md). This repository does not provision
NVUU or edit `tx.ini` automatically; deploy the stage manually after an
existing NVUU RC6 all-gates loader as described in
[Build, install, verify, and roll back](#build-install-verify-and-roll-back).
The feature is independent of the kernel patch series: it does not patch the
NVIDIA driver, does not modify VBIOS, and does not burn any one-time
programmable (OTP) fuse.

> **Current combined stage:** the production second-stage EFI now also
> enables hardware RT/TTU after the codec guard succeeds on the same card
> (`OPT_SM_TTU_EN`, `0x21168`, readback `1`) and writes a separate
> `50hx_rt_log.txt`. The reference build used Ubuntu 22.04 and gnu-efi 3.0.13.
> It is 58,486 bytes with SHA-256
> `1e63be8a8406872f5b0aac7993ed7b82ce33026e6db8882bf3742d0defcdbe80`;
> `verify.sh` now requires both codec and RT logs plus RT=1. The codec
> mechanism, codec-only measurements, and historical transcripts below remain
> valid for their codec scope; see [RT_UNLOCK.md](RT_UNLOCK.md) for RT.

### Hardware limit: one NVDEC and one NVENC on TU102

The wider disable fields do not represent additional populated engines on this
die. NVIDIA's [Video Encode and Decode Support Matrix](https://developer.nvidia.com/video-encode-decode-support-matrix)
lists Quadro RTX 6000/RTX 8000 (TU102) with one NVENC and one NVDEC; its
GeForce entries, including RTX 2080 Ti and Titan RTX, also list one of each.
The [NVIDIA GTC 2019 Turing video technologies presentation](https://developer.download.nvidia.com/video/gputechconf/gtc/2019/presentation/s9331-nvidia-gpu-video-technologies-overview-applications-and-optimization-techniques.pdf)
lists one NVDEC for GeForce RTX and "Turing - others", with multiple NVDECs
only on Quadro/Tesla TU106 (three) and TU104 (two), and states that Turing has
a single NVENC engine.

This was checked directly on all three CMP 50HX cards. A test second-stage EFI
wrote both `OPT_NVDEC_DISABLE` (`0x21378`) and `NVENC_DISABLE` (`0x21414`) to
zero before OS handoff. Readback changed to `0/0`, but
`STATUS_OPT_NVDEC` stayed `0x6`, `STATUS_OPT_NVENC` stayed `0x2`, and RM still
reported only `NVDEC0` and `NVENC0` (`engine_count=9`). The read-only
`NV_PTOP_DEVICE_INFO` table contained one NVDEC entry and one NVENC0 entry,
and the NVDEC1/NVDEC2 windows (`0x834000`, `0x838000`) still returned
`0xbadf1301`. Therefore the production target `0x6`/`0x0` activates every
codec engine present on the card; there are no additional engines to enable.

## Short version

On a stock CMP 50HX the codec engines are masked by fuse-shadow registers:

| Register | BAR0 offset | Stock value | Activated value |
|---|---:|---:|---:|
| `NV_FUSE_OPT_NVDEC_DISABLE` | `0x21378` | `0x7` | `0x6` |
| `OPT_NVENC_DISABLE` / `NVENC_DISABLE` | `0x21414` | `0x3` | `0x0` |
| `STATUS_OPT_NVDEC` | `0x21C24` | `0x7` | `0x6` |
| `STATUS_OPT_NVENC` | `0x21D68` | `0x3` | `0x2` |

Writing `6` and `0` is accepted only while the NVUU all-gates payload has
opened the fuse-shadow access preconditions (`EN_SW_OVERRIDE=1`,
`FUSE_WDATA=0`, `FLOORSWEEP_PLM=0xffffffff`, and the PMGR gates open). The
second-stage EFI waits for the OS driver to initialize GSP/RM with these
values in place. RM then reports `NVDEC0` and `NVENC0` on every card, and
`h264_nvenc`, `hevc_nvenc`, `h264_cuvid`, and `hevc_cuvid` work.

## Why the stock card exposes no codecs

A stock CMP 50HX has `OPT_NVDEC_DISABLE=0x7` and `NVENC_DISABLE=0x3`. Before
activation the NVIDIA driver initializes GSP/RM without `NVDEC0`/`NVENC0`
engine classes, and the NVDEC register windows read the sentinel value
`0xbadf1301`. This is a fuse-shadow restriction, not a missing kernel class or
a driver configuration toggle.

The raw device values were read from BAR0 through `resource0` before any
writes. They were identical on all three GPUs. The fuse bits match the
corresponding retail TU106 pattern (RTX 2060: NVDEC `6`/status `6`, NVENC
`0`/status `2`): bit 0 is the active disable bit, while the remaining bits
stay fixed.

A read-only register snapshot on the stock CMP 50HX showed:

| Register | Offset | Value | Meaning |
|---|---:|---:|---|
| `PMC_ENABLE` | `0x200` | `0x90fdd1c1` | PMC codec bits already set (NVDEC0/1/2, NVENC0/1, NVJPG0) |
| `NVDEC_DISABLE_CP` | `0x21458` | `0x0` | no CP disable |
| `NVENC_DISABLE_CP` | `0x2145C` | `0x0` | no CP disable |
| `NVDEC_DEFECTIVE` | `0x215E0` | `0x0` | not marked defective |
| `NVENC_DEFECTIVE` | `0x215DC` | `0x0` | not marked defective |
| `CTRL_OPT_NVDEC` | `0x21824` | `0x0` | no extra control mask |
| `CTRL_OPT_NVENC` | `0x21968` | `0x0` | no extra control mask |

This is why the software problem reduces to clearing two fuse-shadow disable
fields before the driver initializes the engines.

### Why a write was possible at all

The first live check wrote the two fuse registers from Linux with `resource0`
while the driver was loaded, observed `7 -> 6` and `3 -> 0`, saw the status
registers become `6` and `2`, then immediately restored `7` and `3`. The values
were accepted only under the open gates listed below. The test proved that the
disable bits are writable shadow state rather than immutable OTP fuses. That
is why a pre-OS write is sufficient.

## Required preconditions: the NVUU all-gates stage

The codec EFI is a **second stage**, not a standalone unlocker. It relies on
the NVUU RC6 TU10x all-gates payload, which runs first and leaves the
following state on every `10de:1e09` card:

| Register | BAR0 offset | Required value |
|---|---:|---:|
| `EN_SW_OVERRIDE` | `0x21040` | `0x1` |
| `FUSE_WDATA` | `0x2100C` | `0x0` |
| `FLOORSWEEP_PLM` | `0x210DC` | `0xffffffff` |
| PMGR gate `E5C4` | `0x0E5C4` | `0xffffffff` |
| PMGR gate `E2B0` | `0x0E2B0` | `0xffffffff` |
| PMGR gate `E2B4` | `0x0E2B4` | `0xffffffff` |

The codec application reads all six values and refuses to write unless every
value matches exactly. On the reference host, NVUU uses:

```ini
tpc_unlock = all-off
quadro = false
chain_target = \EFI\50HX\50HXUNLK-CODEC.EFI
```

The TPC `all-off` payload is still what opens the gates for every GPU; the
codec stage does not reimplement the NVUU exploit or open the gates itself.
The `chain_target` redirect makes NVUU call the codec EFI instead of loading
the Ubuntu shim directly. The codec EFI then loads the shim itself, so the
boot path is:

```text
NVUU RC6 all-gates (all GPUs)
  -> \EFI\50HX\50HXUNLK-CODEC.EFI
       clear fuse-shadow on every 10de:1e09
       verify readback and STATUS
  -> \EFI\ubuntu\shimx64.efi
  -> Ubuntu
  -> nvidia driver / GSP / RM initializes with NVDEC0 and NVENC0 present
```

`tx.ini` is parsed by NVUU. Keep the pre-codec original, with
`chain_target = \EFI\ubuntu\shimx64.efi` (or the prior shim target), as
`\tx.ini.bak-pre-codec` on the ESP before changing `chain_target`. A reference
configuration hash on the production host is:

```text
sha256(tx.ini)                 5d5d05ab20a1a2242f2f4a87f1301c3eb9fc986a544d0217742536c78235e35e
sha256(tx.ini.bak-pre-codec)   44941323ded4dc3ee5db6c79ee933d27ff2cd4eff0c114a0620731799654e6d9
```

## Second-stage EFI implementation

Source: [`codec_clear_efi.c`](../codec-fuse/codec_clear_efi.c). Build script:
[`build.sh`](../codec-fuse/build.sh).

The application runs as an x86_64 UEFI application built with gnu-efi. Its
main path is:

1. Clear the previous `\50hx_codec_log.txt` so a verifier never reads stale
   results from an earlier boot.
2. Enumerate PCI configuration space with legacy CF8/CFC access, checking all
   buses, devices, and present functions for exact vendor/device ID
   `0x10de:0x1e09` (`0x1E0910DE`).
3. For each matching GPU:
   - enable PCI Memory Space decoding if it is off (this was already on in
     the production path, so normal boots do not write PCI config space);
   - reject I/O BARs, invalid BAR0 values, and 64-bit BAR0 above 4 GiB;
   - read the six gate/precondition registers;
   - read `OPT_NVDEC_DISABLE`, `OPT_NVENC_DISABLE`, both `STATUS` registers,
     the `*_CP`, `*_DEFECTIVE`, `CTRL_OPT_*`, and `PMC_ENABLE` diagnostic
     registers;
   - require `EN_SW_OVERRIDE=1`, `FUSE_WDATA=0`, `FLOORSWEEP_PLM=ffffffff`,
     and all three PMGR gates `ffffffff`;
   - accept only the stock `(NVDEC=0x7, NVENC=0x3)` or already-cleared
     `(0x6, 0x0)` fuse values. Any other value — including `0xffffffff`,
     `0xbadfxxxx`, or a value with unexpected bits — is skipped with
     `RESULT SKIP` and no write happens;
   - write the proven target values `OPT_NVDEC_DISABLE=0x6` and
     `OPT_NVENC_DISABLE=0x0`, using only the offset values listed above;
   - wait briefly, then require exact readback `6/0` and exact status
     `6/2`. On any mismatch it restores the previously read fuse values and
     emits `RESULT FAIL`.
4. Log one `RESULT PASS` line per card and a final `cards processed: N` line.
5. Chainload `\EFI\ubuntu\shimx64.efi` from the same filesystem device as the
   codec EFI. If chainloading fails, it logs the status and returns to the
   firmware.

The code never writes `FUSE_WDATA`, never sets `CMD_WRITE`, never flashes the
VBIOS, and never performs OTP burning. The only MMIO writes on the success
path are the two fuse-shadow values. The only PCI config write is the
conditional Memory Space enable mentioned above.

### Integrity and safety guards

- Exact VID/DID filter: only `10de:1e09` is touched.
- Gate precondition check on every card before any write.
- Strict fuse-value whitelist, added after the initial activation; the first
  production binary (`5c9a34e8...`) had the write path but not this guard. The
  guarded build is `0239f287...`.
- Fixed target values and exact readback/status checks.
- Restore of the original fuse values on a failed write/validation.
- Log starts fresh every boot and records the raw gate, fuse, and status
  values for post-boot audits.
- `build.sh` compiles with `-Wall -Wextra -Werror`.

## Host-side result

After a boot through the codec stage, NVIDIA RM on each of the three GPUs
reports `engine_count=9` and includes `NVDEC0` (`type 0x13`) and `NVENC0`
(`type 0x1b`), each with `num_classes=1`. Before activation RM had
`engine_count=7` and no NVDEC/NVENC engine classes. The `NVDEC0` BAR window at
`0x830000` now reads live engine registers instead of `0xbadf1301`:

```text
NVDEC0 window 0x830000: 00000000 00000000 00000010 0000fc24
```

`NVDEC1` (`0x834000`) and `NVDEC2` (`0x838000`) remain `0xbadf1301`; only
NVDEC0 and NVENC0 are activated. The `STATUS_OPT_NVDEC=0x6` and
`STATUS_OPT_NVENC=0x2` values survive driver initialization, matching the
post-write readback.

A production boot log is available at `\50hx_codec_log.txt` on the ESP. Each
of the three entries contains:

```text
=== 03:00.0 CMP50HX id=1e0910de ===
gates EN=00000001 WDATA=00000000 FS=ffffffff E5C4=ffffffff E2B0=ffffffff E2B4=ffffffff
pre NVDEC=00000007/00000007 NVENC=00000003/00000003 ...
wrote NVDEC=00000006 NVENC=00000000 -> readback 00000006/00000000 status 00000006/00000002
RESULT PASS: NVDEC_DISABLE=00000006 NVENC_DISABLE=00000000 (left cleared for driver init)
...
cards processed: 3
```

The same pattern is logged for `81:00.0` and `82:00.0`.

## Additional live verification on the 2027-01-01 server

The three-card test server used Linux `7.2.9-cmp50hx` and NVIDIA open modules
`610.43.03`. NVUU `v2.3.0-rc6` ran with `tpc_unlock=all-off` and
`quadro=false`. The same second-stage EFI enabled NVDEC0, NVENC0, and RT/TTU.
The server kept its `170 W`, `+200 MHz` core, and `+1000 MHz` memory profile.

The combined EFI SHA-256 was
`7b552d8c80127a4b68b7562811ac3b868042a1b2a0c87f347811ed856eff1c82`.
The ESP logs had three codec `RESULT PASS` lines and three RT `PASS` lines.

| GPU BDF | NVDEC/status | NVENC/status | RT bit | FFmpeg checks |
|---|---:|---:|---:|---|
| `0000:03:00.0` | `6/6` | `0/2` | `1` | H.264/HEVC encode and decode pass |
| `0000:04:00.0` | `6/6` | `0/2` | `1` | H.264/HEVC encode and decode pass |
| `0000:06:00.0` | `6/6` | `0/2` | `1` | H.264/HEVC encode and decode pass |

`codec-fuse/verify.sh --functional` returned `VERIFY PASS`. It ran one-second
H.264 and HEVC encode/decode smoke checks on every card. This test checked
function. It did not measure codec frame rates. See
[`RT_UNLOCK.md`](RT_UNLOCK.md) for the ray-query checks and Blender results.

The Windows release embeds the same guarded stage in the main
`50HXUNLK.EFI`; it does not use the NVUU `tx.ini` chain. We tested that image
on one card before Linux boot. We did not live-test the Windows Boot Manager
path on CMP 50HX hardware. The current Windows EFI scan selects one card per
launch.

## Performance benchmark

Measured on the reference three-GPU host (3x CMP 50HX, NVIDIA 610.43.03,
FFmpeg 4.4.2, 2x Xeon E5-2680 v4 / 56 threads). `llama-server.service` and
`cmp-idle-governor.service` were stopped for the run; the cards stayed at P3
with 1890-1935 MHz SM, 5000 MHz memory, and the 170 W limit. GPU processes
were pinned to physical cards by UUID. Every run exited zero and reported the
expected frame count.

| Operation | CPU software | NVENC/NVDEC, one GPU (min / avg / max) | Three GPUs parallel | Speedup, one / three GPUs |
|---|---:|---:|---:|---:|
| H.264 encode, 1080p60, 6 Mbps | libx264 `veryfast`: 137.01 fps | 266.37 / 268.59 / 271.52 fps | 710.82 fps | 1.96x / 5.19x |
| HEVC encode, 1080p60, 6 Mbps | libx265 `medium`: 26.66 fps | 284.93 / 287.69 / 289.61 fps | 754.89 fps | 10.79x / 28.32x |
| H.264 decode, 1080p60, 12 Mbps | native `h264`, 4 threads: 528.22 fps | 696.97 / 702.73 / 709.03 fps | 1874.81 fps | 1.33x / 3.55x |
| HEVC 4K30 Main 10 decode, 20 Mbps | native `hevc`, 8 threads: 123.59 fps | 318.75 / 321.51 / 324.43 fps | 835.29 fps | 2.60x / 6.76x |

Encoding used 1200 frames at 1080p60, CBR 6 Mbps; NVENC used preset P5 / HQ.
Decoding used 3000 H.264 frames and 1200 HEVC frames. The NVDEC rows use
`-hwaccel cuda -hwaccel_output_format cuda`, keeping decoded frames in GPU
memory and measuring the decoder itself. CPU decode threads were tuned because
FFmpeg's software decoders are slower with all 56 threads: the best results
were 4 threads for H.264 and 8 threads for HEVC (56 threads gave 334.10 and
35.15 fps). CPU presets are common software presets, not a claim of identical
output quality.

With `-c:v h264_cuvid` / `hevc_cuvid` outputting frames to system memory,
single-GPU rates were 717.79 / 580.10 / 715.96 fps for H.264 and
309.02 / 150.12 / 312.94 fps for HEVC; three-GPU aggregate was 1485.82 fps
for H.264 and 319.36 fps for HEVC. That path includes a GPU-to-host copy of
every frame and is sensitive to NUMA/memory placement; it is not the NVDEC
engine limit. With on-GPU output, all three cards are within about 2% and
three-GPU scaling reaches 86.6-88.9% of the sum of single-GPU rates.

The cards had 66 / 62 / 60 active SMs (GPU0 / GPU1 / GPU2). Codec throughput
does not correlate with that count: the 60-SM GPU2 slightly exceeded the 62-SM
GPU1 for HEVC NVENC, HEVC NVDEC, and H.264 NVDEC. NVDEC/NVENC are
fixed-function engines independent of the shader SM array. Both background
services were restored after the measurements; `llama-server` returned to
`/health=200`, links remained Gen3 x16, and there were no NVRM Xid or GPU AER
errors.

## Build, install, verify, and roll back

The top-level `install.sh` in this repository installs the patched Linux stack
and its repository files, but it does not provision NVUU or modify `tx.ini`.
Set up NVUU RC6 all-gates with `tpc_unlock = all-off` and `quadro = false`
first; the codec stage is then installed after it. The commands below modify
the ESP and need root; `verify.sh` also needs root to read `resource0`.

### Build

Requirements: `build-essential` and `gnu-efi` headers/startup objects. The
reference build used Ubuntu 22.04's gnu-efi 3.0.13.

```bash
cd codec-fuse
sudo apt-get install build-essential gnu-efi
./build.sh
```

The current combined codec+RT build creates `50HXCODEC.EFI` (58,486 bytes on
the reference build) with sha256:

```text
1e63be8a8406872f5b0aac7993ed7b82ce33026e6db8882bf3742d0defcdbe80  50HXCODEC.EFI
```

The exact binary hash can vary with the gnu-efi toolchain version; the source
and the build flags are the audited inputs.

### Install after NVUU

Prerequisites:

- Ubuntu shim at `\EFI\ubuntu\shimx64.efi` on the ESP;
- UEFI boot with Secure Boot off (the NVUU and codec EFI apps are unsigned);
- an existing NVUU v2.3.0-rc6 TU10x all-gates installation whose `tx.ini`
  contains `tpc_unlock = all-off` and `quadro = false`.

```bash
cd codec-fuse
./build.sh
sudo install -m 0644 50HXCODEC.EFI /boot/efi/EFI/50HX/50HXUNLK-CODEC.EFI
sudo cp -a /boot/efi/tx.ini /boot/efi/tx.ini.bak-pre-codec
# set chain_target = \EFI\50HX\50HXUNLK-CODEC.EFI in /boot/efi/tx.ini,
# preserving i_know_what_i_am_doing, output, tpc_unlock, quadro and CRLF
```

Reboot (`sudo reboot`). NVUU calls the codec EFI, which fixes the fuse-shadow
values and then chainloads `\EFI\ubuntu\shimx64.efi`. After the reboot, run the
verifier from the repository root:

```bash
sudo bash codec-fuse/verify.sh --functional
```

If the ESP is mounted elsewhere, adjust the paths. When the repository is
installed under `/opt/cmp50hx-unlock`, the verifier is also available as
`/opt/cmp50hx-unlock/codec-fuse/verify.sh`.

### Host verification

`verify.sh` is read-only (except for temporary files created under `/tmp` in
`--functional` mode). It checks:

- `chain_target` in `tx.ini` points at `\EFI\50HX\50HXUNLK-CODEC.EFI`;
- the codec EFI exists and the fresh codec log has one `RESULT PASS` per detected
  `10de:1e09` card, the matching `cards processed: N`, and no `FAIL`/`SKIP`;
- the fresh RT log has one `RT RESULT PASS` per card and no `FAIL`/`SKIP`;
  both logs carry `BOOT_EPOCH` compared with `/proc/stat btime` (±300 s);
- on each card, the six gate/precondition values, exact fuse/status readback
  `NVDEC=0x6/0x6`, `NVENC=0x0/0x2`, `OPT_SM_TTU_EN=0x1`, and a live NVDEC0
  window that is not the `0xbadf1301` sentinel;
- with `--functional`, H.264 and HEVC NVENC encoding and H.264 and HEVC NVDEC
  decoding on every GPU selected by UUID.

The final production run printed:

```text
codec EFI sha256: 0239f2873dae755a1b145afd2be1b040616bc132d2e2951ade99e6e49afeaa22
chain_target: \EFI\50HX\50HXUNLK-CODEC.EFI
codec log: 3 PASS, 3 processed, cards=3
PASS 0000:03:00.0: gates=True NVDEC=0x6/0x6 NVENC=0x0/0x2 NVDEC0=['00000000', '00000000', '00000010', '0000fc24']
PASS 0000:81:00.0: gates=True NVDEC=0x6/0x6 NVENC=0x0/0x2 NVDEC0=['00000000', '00000000', '00000010', '0000fc24']
PASS 0000:82:00.0: gates=True NVDEC=0x6/0x6 NVENC=0x0/0x2 NVDEC0=['00000000', '00000000', '00000010', '0000fc24']
FUSE/LOG CHECK PASS
PASS GPU 0 (GPU-ef97cb4e-71db-ad4c-675f-5b24579ee315): h264_nvenc hevc_nvenc h264_cuvid hevc_cuvid
PASS GPU 1 (GPU-1d2cb886-dafd-9cd9-1474-fa0590dd727f): h264_nvenc hevc_nvenc h264_cuvid hevc_cuvid
PASS GPU 2 (GPU-66cd91d4-aa43-3601-392e-de7ff2214b19): h264_nvenc hevc_nvenc h264_cuvid hevc_cuvid
FUNCTIONAL CODEC CHECK PASS
VERIFY PASS
```

`verify.sh --functional` exits non-zero if any card, log entry, fuse/status
value, NVDEC0 window, or codec smoke test fails.

### Disable only the codec stage

Keep NVUU/TPC/Gen3 configured but point the chain back to the Ubuntu shim:

```bash
sudo cp -a /boot/efi/tx.ini.bak-pre-codec /boot/efi/tx.ini
sudo reboot
```

This leaves NVUU, TPC `all-off`, Gen3, and the rest of the system stack
configured as before. The codec EFI opens with fuses `7/3` and no codec
engines. If the backup was not kept, set `chain_target` back to the prior
shim path while keeping `tpc_unlock = all-off` and `quadro = false`.

### Why the change is volatile

The fuse writes affect volatile shadow registers. A full power cycle returns
the cards to `NVDEC=0x7`, `NVENC=0x3`, and no codec engines, while the next
NVUU boot re-applies the codec stage and brings them back. `tx.ini` remains
the permanent chain configuration; to stop re-applying the codec activation,
restore `tx.ini.bak-pre-codec` rather than merely power-cycling the host.

## Validation evidence

All tests were run on the reference production host with three CMP 50HX cards
(`0000:03:00.0`, `0000:81:00.0`, `0000:82:00.0`), NVUU RC6 multi-GPU TPC
`all-off`, and NVIDIA 610.43.03.

| Check | Result |
|---|---|
| Pre-OS codec stage on all three cards | `RESULT PASS` ×3; readback `6/0`; status `6/2`; `cards processed: 3` |
| RM engine inventory | `engine_count=9`; `NVDEC0` and `NVENC0` present on all 3; `num_classes=1` each |
| NVDEC0 window | Reads live registers instead of `0xbadf1301` on all 3 |
| FFmpeg encode | `h264_nvenc` and `hevc_nvenc` return `rc=0` on all 3 GPUs |
| FFmpeg decode | `h264_cuvid` and `hevc_cuvid` return `rc=0` on all 3 GPUs |
| Binding | CUDA UUID selection via `CUDA_VISIBLE_DEVICES`; encoder utilization appears on the selected GPU |
| Concurrent encoder load | 8-second 1080p60 H.264 on all 3 GPUs simultaneously; `rc=0` on all; `utilization.encoder` 71% / 88% / 13% |
| Normal reboot persistence | After reboot, three `RESULT PASS` lines, codec engines in RM, and `h264_nvenc` `rc=0` on every GPU |
| Guarded production build | Installed and rebooted; all three cards again passed; final `verify.sh --functional` returned `VERIFY PASS` |
| Platform state | All GPU and root-port links `8.0 GT/s x16`; CUDA SM 62/66/60 (from NVUU TPC, not codec); `llama-server` active, `/health=200` |
| Stability | No `NVRM: Xid` and no GPU AER errors after the codec tests or after reboot |

The `62/66/60` SM counts come from the NVUU TPC `all-off` activation on this
host; the codec stage changes only the two fuse-shadow registers documented
above.

### Building and testing the guarded EFI

The guarded EFI was built from this `codec-fuse/` directory with
`bash build.sh`, deployed into the NVUU boot chain, and validated after a
reboot. `verify.sh --functional` returned `VERIFY PASS` on all three cards.

## Known limitations and unresolved risks

1. **Not standalone.** The codec stage requires NVUU all-gates (or an
   equivalent loader) to leave the gate registers in the exact state above.
   Without them it logs `RESULT SKIP` and does not write.
2. **One engine of each type.** TU102 contains one NVDEC and one NVENC, and
   both are active. The NVDEC1/NVDEC2 windows still read `0xbadf1301` because
   those instances are not present. Clearing every disable bit (`NVDEC=0`,
   `NVENC=0`) before boot still leaves status `6/2` and exposes no additional
   RM engines.
3. **Linux and Ubuntu shim only in this implementation.** The chainload path
   is hard-coded to `\EFI\ubuntu\shimx64.efi`. Other distributions need a
   source change and revalidation. Windows driver/app behavior is not tested.
4. **Platform assumptions.** x86_64 UEFI, legacy PCI CF8/CFC configuration
   access, BAR0 below 4 GiB, and a BAR big enough to cover the fuse and NVDEC
   windows. 64-bit BAR0 above 4 GiB and I/O BARs are rejected. Secure Boot
   must be off or the codec EFI must be loaded through a trusted chain; the
   production checks used Secure Boot off.
5. **Volatile state.** Power cycling reverts the fuse shadow; the boot chain
   re-applies it on every boot. If the chain is changed, activation stops.
6. **Hardware scope.** Only `10de:1e09` CMP 50HX was tested. No claim is made
   for other TU102 boards or for AV1 encode/decode; Turing does not have AV1
   hardware encode.
7. **Codec coverage.** The verification covers H.264 and HEVC encode/decode.
   Other APIs (for example CUDA decode interop or application-specific NVENC
   presets) were not exhaustively tested.
8. **Display is independent; RT is a sibling fuse-shadow write.** This codec
   write itself does not enable display output, extra SMs, or extra memory.
   The production second-stage EFI additionally writes `OPT_SM_TTU_EN`
   (`0x21168`) after the codec guard succeeds, which enables hardware RT/TTU;
   see [RT_UNLOCK.md](RT_UNLOCK.md). Display remains a separate
   hardware/soldering and software experiment.

## Audit notes and source map

The final review checked the following invariants against the implementation
and live production boot:

- only `10de:1e09` cards are modified, and only after all six gate
  preconditions match;
- invalid/poisoned fuse reads (`0xffffffff`, `0xbadfxxxx`, or any value other
  than `7/3` or `6/0`) cannot reach a write;
- the success path writes exactly `0x21378=0x6` and `0x21414=0x0`, and
  validates readback `6/0` plus exact status `6/2`;
- failed validation restores the original fuse values and is reported as
  `RESULT FAIL`; `verify.sh` rejects `FAIL`/`SKIP` logs and stale/missing pass
  counts;
- EEPROM/OTP writes (`FUSE_WDATA`/`CMD_WRITE`) are never performed;
- deployment keeps a pre-codec `tx.ini.bak-pre-codec`; `verify.sh` checks the
  new `chain_target` and the fresh per-boot log;
- the build uses `-Wall -Wextra -Werror`;
- the production binary deployed for the final test is the guarded build
  `0239f287...`; the earlier `5c9a34e8...` binary is retained only as a
  historical pre-guard build.

Files:

- [`codec_clear_efi.c`](../codec-fuse/codec_clear_efi.c) — second-stage UEFI application.
- [`build.sh`](../codec-fuse/build.sh) — reproducible gnu-efi build.
- [`verify.sh`](../codec-fuse/verify.sh) — read-only host verification and optional codec smoke tests.
- [`codec-fuse/README.md`](../codec-fuse/README.md) — operator quick guide.

Related background in this repository:

- [Linux PCIe Gen3 and TPC guide](LINUX-GEN3.md) — the NVUU/multi-GPU TPC
  context and why `tpc_unlock = all-off` is used for all cards.
- [CMP 50 HX research path](CMP50HX.md) — register map, RT/display context,
  and historical codec baseline.
