# CMP 50HX RT/TTU activation (`OPT_SM_TTU_EN`)

Status: **production-verified on three CMP 50HX cards** (`10de:1e09`, TU102,
Linux, NVIDIA 610.43.03). The production second-stage EFI enables the hardware
RT/TTU engines on every boot, in addition to NVDEC0/NVENC0, by writing
`OPT_SM_TTU_EN` (`BAR0+0x21168`, bit 0) to `1` before the NVIDIA driver/GSP
initializes. The write is volatile, fail-closed, verified by readback and
survives normal reboots through the NVUU → codec+RT EFI → Ubuntu chain.

No VBIOS flash, OTP burn, kernel-module change, or `FUSE_WDATA`/`CMD_WRITE`
access is involved.

## Result in one page

- Stock/previous state: `OPT_SM_TTU_EN=0`; RM's RT count is zero unless the
  host reporting patch overrides it; Vulkan RT extensions can be exposed by
  that override, but the first ray-query instruction faults in the SM with
  `INVALID_OPCODE` and `Xid 109`.
- Activated state: `OPT_SM_TTU_EN=1`; the same Vulkan ray-query shader
  completes with correct hit/miss results, zero Xid/AER, and survives normal
  reboots.
- What made the difference: **Row-0/1 fuse re-sense**. `OPT_SM_TTU_EN` is in
  the Row-0/1 fuse-shadow range (`0x21100..0x21ffc`, 960 words). A plain host
  write with `EN_SW_OVERRIDE=1` is ignored while the `DISABLE_SW_OVERRIDE`
  latch is active. The re-sense sequence (`FUSE_DEBUGCTRL |= 0x20`,
  `FUSE_CTRL = 3`) clears that latch; with `EN_SW_OVERRIDE=1` the shadow bit
  then becomes writable.
- NVUU RC6 TU10x `all-gates` with `tpc_unlock = all-off` already performs the
  Row-0/1 re-sense in its TPC stage and leaves `EN_SW_OVERRIDE=1` before it
  chainloads the second-stage EFI. The production EFI therefore writes the RT
  bit after NVUU, before GSP starts. After Linux has loaded, `DEBUGCTRL_PLM`
  reads `0xffffffef` (bit 4 closed) and the host can no longer reproduce the
  re-sense; a pre-OS stage is required on every boot.

## Why previous RT attempts failed

Earlier work in [`CMP50HX.md`](CMP50HX.md) and
[`CMP50HX-SHARED-OBJECT-AUDIT.md`](CMP50HX-SHARED-OBJECT-AUDIT.md) proved that:

- the user-space Vulkan/compiler path and RT count API gate were open;
- the first ray-query machine-code group raised SM warp error 9,
  `INVALID_OPCODE`, followed by FECS timeout and Xid 109;
- direct BAR0 writes to `0x21168` from Linux and an earlier signed-Booter
  write did not stick, because no Row-0/1 re-sense had been performed in those
  paths.

Those experiments did not test an explicit `DEBUGCTRL.SENSE_ZERO`/`FUSE_CTRL=3`
re-sense followed by `EN_SW_OVERRIDE=1` and the RT shadow write. The current
production path does exactly that (the re-sense is provided by NVUU's TPC
stage; the second-stage EFI performs the guarded RT write). The historical
negative results remain valid for their original scope.

## Fuse and register map

All addresses are BAR0 offsets on `10de:1e09`.

| Register | Address | Purpose in this activation |
|---|---:|---|
| `FUSE_CTRL` | `0x21000` | Fuse controller state/command. Before the EFI write it is `0xc0040000`: state IDLE (`(v & 0x1f0000) == 0x040000`) and command 0 (`(v & 3) == 0`). |
| `FUSE_WDATA` | `0x2100c` | Must be `0`; never written by any CMP 50HX tool. |
| `FUSE_EN_SW_OVERRIDE` | `0x21040` | Must be `1` (left by NVUU); allows shadow writes while the Row-0/1 latch is clear. |
| `FUSE_DEBUGCTRL` | `0x21060` | Bit 5 `0x20` is `SENSE_ZERO`; NVUU uses it for Row-0/1 re-sense and restores the register to `0`. |
| `FLOORSWEEP_PLM` | `0x210dc` | Must be `0xffffffff`; opened by NVUU. |
| `DEBUGCTRL_PLM` | `0x210e0` | Must have bit 4 (`0x10`) set at pre-OS time (observed `0xffffffff` in the EFI log). After Linux boots it reads `0xffffffef`. |
| `OPT_SM_TTU_EN` | `0x21168` | Target fuse shadow. Bit 0 enables the Tree Traversal Unit (RT cores). Only values `0` and `1` are accepted as old state; the target is exactly `1`. |
| PMGR gates `E5C4`, `E2B0`, `E2B4` | `0x0e5c4`, `0x0e2b0`, `0x0e2b4` | Must all be `0xffffffff`; opened by NVUU. |
| `OPT_NVDEC_DISABLE` | `0x21378` | Codec field; `7 -> 6` on the same card before RT is attempted. |
| `OPT_NVENC_DISABLE` | `0x21414` | Codec field; `3 -> 0` on the same card before RT is attempted. |

`DEBUGCTRL_PLM` and `FUSE_DEBUGCTRL` are different registers. The latter is
the sense-control register at `0x21060`; the former is the write-protection
mask at `0x210e0`.

## NVUU re-sense and boot sequence

The production chain is:

```text
NVUU RC6 TU10x all-gates (tpc_unlock = all-off, quadro = false)
  -> codec+RT second-stage EFI
  -> \EFI\ubuntu\shimx64.efi -> Linux -> nvidia/GSP/RM
```

The Windows release uses an integrated `build.sh --codec-rt` image. It runs
the same guarded codec and RT/TTU writes after the compute and Gen3 stages, then
uses the existing EFI loader search to start Windows Boot Manager. The current
EFI selects one card per launch. We tested this integrated image on the server
before Ubuntu boot. We did not test Windows Boot Manager on CMP 50HX hardware.

Evidence from the reference host's `loader.log`:

```text
TPC-EDIT: SENSE DEBUGCTRL before=0x00000000 armed_rb=0x00000020 used=0x00000020 after_rb=0x00000000
          FUSE_CTRL after_cmd=0xc0060000 at_idle=0xc0040000 nonidle=true polls=6
          shadows_changed=21 resense_cleared=false resense_restore_ok=None
TPC-EDIT: SHADOWS restored=8 failed=0 non_overridable_dropped=2
TPC-EDIT: EN_SW 0x0 -> 0x1
TPC-EDIT: GATE_KEEP_OPEN DEBUGCTRL_PLM addr=0x000210e0 value=0xffffffff open_bit=true
```

`resense_cleared=false` is the Ada-specific `SECURE_FUSE_RESENSE_DISABLE`
probe result and is always false on Turing; it does not mean the Turing
re-sense failed. The Turing re-sense is shown by `DEBUGCTRL=0x20`, the
non-idle `FUSE_CTRL` transition, `shadows_changed=21`, the successful shadow
restore/writes, and `EN_SW 0x0 -> 0x1`.

The second-stage EFI then performs, per card:

1. Codec guard and writes (`NVDEC=6`, `NVENC=0`), readback `6/0` and status
   `6/2`; on any mismatch restore and stop RT processing for that card.
2. RT guard (all conditions below) and read/write of `0x21168`:

```text
RT: id=1e0910de EN=00000001 WDATA=00000000 FS=ffffffff PMGR=ffffffff/ffffffff/ffffffff
RT: CTRL=c0040000 DEBUGCTRL=00000000 DEBUGCTRL_PLM=ffffffff OPT_SM_TTU_EN=00000000 codec_ok=1
RT RESULT PASS: wrote OPT_SM_TTU_EN=1 old=00000000 readback=00000001
```

3. Chainload `\EFI\ubuntu\shimx64.efi` regardless of RT outcome.

## Production guard

Implemented in [`codec-fuse/rt_shadow_logic.h`](../codec-fuse/rt_shadow_logic.h)
and called from [`codec-fuse/codec_clear_efi.c`](../codec-fuse/codec_clear_efi.c).
A write is permitted only when **all** of the following hold on that same
card:

- packed PCI ID is exactly `10de:1e09`;
- `EN_SW_OVERRIDE == 1` and `FUSE_WDATA == 0`;
- `FLOORSWEEP_PLM == 0xffffffff`;
- PMGR `0xE5C4`, `0xE2B0`, `0xE2B4` each equal `0xffffffff`;
- `FUSE_DEBUGCTRL == 0`;
- `DEBUGCTRL_PLM & 0x10` is non-zero;
- `FUSE_CTRL` is not poison (`0xffffffff`/`0xbadfxxxx`), is IDLE
  (`(v & 0x1f0000) == 0x040000`) and has command 0 (`(v & 3) == 0`);
- old `OPT_SM_TTU_EN` is exactly `0` or `1`;
- the codec guard/readback for this card succeeded.

If the old value is `1`, the stage reports PASS without writing
(idempotent). If it is `0`, it writes exactly `1`, waits 1 ms and reads it
back. A mismatch restores the old value (only `0` or `1` can occur) and logs
`RT RESULT FAIL`; otherwise `RT RESULT PASS`. All other conditions log
`RT RESULT SKIP` without writing. The EFI never writes `FUSE_WDATA`,
`CMD_WRITE`, or any OTP location; its only MMIO writes are the codec fuse
shadows, the RT fuse shadow, and their rollback paths.

The complete write-site audit on the production source is:

```text
wr32(base, RT_OPT_SM_TTU_EN, 1u);     # apply
wr32(base, RT_OPT_SM_TTU_EN, restore); # rollback only
wr32(base, 0x21378, 0x6);              # codec apply
wr32(base, 0x21414, 0x0);              # codec apply
wr32(base, 0x21378, old_nd);           # codec rollback
wr32(base, 0x21414, old_ne);           # codec rollback
```

## Logs and verification

The EFI clears and writes two files on the ESP at every boot:

| File | Contents |
|---|---|
| `\50hx_codec_log.txt` | `BOOT_EPOCH=<unix-seconds>`, one `RESULT PASS` per card, `cards processed: N`, shim chainload. |
| `\50hx_rt_log.txt` | `BOOT_EPOCH=<unix-seconds>`, gate/fuse values per card, one `RT RESULT PASS` per card, `cards processed: N`. |

`BOOT_EPOCH` is written by the EFI from the UEFI runtime clock. `verify.sh`
compares it with `/proc/stat` `btime` and rejects a stale log if the difference
is greater than 300 seconds. This proves the logs belong to the current boot,
not a previous activation.

Run the read-only production verifier as root:

```bash
sudo bash codec-fuse/verify.sh --functional
```

It checks `chain_target`, the fresh codec and RT logs, exact pass counts/no
FAIL/SKIP, gates, `NVDEC=6/0` with statuses `6/2`, `OPT_SM_TTU_EN=1`, and the
live NVDEC0 window. With `--functional` it runs H.264/HEVC NVENC encode and
NVDEC decode on every GPU. The verifier covers the activation state and logs;
it does not itself submit ray-query work. If the second stage is bypassed
(`chain_target` points at the Ubuntu shim) it reports that it is disabled and
exits 1; a codec-only installation fails the RT log/fuse checks.

## Build, install, and roll back

The top-level `install.sh` in this repository installs the patched Linux stack
and does not provision NVUU or edit `tx.ini`. First set up NVUU RC6 TU10x
all-gates with `tpc_unlock = all-off` and `quadro = false` as described in the
[main README](../README.md). Then build and install the combined codec+RT
stage manually:

```bash
cd codec-fuse
sudo apt-get install build-essential gnu-efi
./build.sh
sudo install -m 0644 50HXCODEC.EFI \
  /boot/efi/EFI/50HX/50HXUNLK-CODEC.EFI
sudo cp -a /boot/efi/tx.ini /boot/efi/tx.ini.bak-pre-codec
```

Set `chain_target = \EFI\50HX\50HXUNLK-CODEC.EFI` in `/boot/efi/tx.ini`,
preserving the other keys and CRLF line endings, then reboot and verify:

```bash
sudo reboot
sudo bash codec-fuse/verify.sh --functional
sudo bash tools/rt-bench/verify.sh
```

The chain is now NVUU -> codec+RT EFI -> Ubuntu shim. To disable the second
stage while keeping NVUU, TPC, and Gen3, restore the saved `tx.ini` and reboot:

```bash
sudo cp -a /boot/efi/tx.ini.bak-pre-codec /boot/efi/tx.ini
sudo reboot
```

A full power-off resets all volatile fuse shadows. A normal reboot re-applies
the selected stage.

## Functional validation on the reference host

Reference host: Supermicro X99-class `llm`, Linux `6.8.0-136-generic`,
NVIDIA 610.43.03, three CMP 50HX cards:

| GPU | PCI BDF | UUID | Active SMs (TPC) |
|---|---|---|---:|
| 0 | `0000:03:00.0` | `GPU-ef97cb4e-71db-ad4c-675f-5b24579ee315` | 62 |
| 1 | `0000:81:00.0` | `GPU-1d2cb886-dafd-9cd9-1474-fa0590dd727f` | 66 |
| 2 | `0000:82:00.0` | `GPU-66cd91d4-aa43-3601-392e-de7ff2214b19` | 60 |

After the production EFI was installed and the host rebooted:

- `50hx_rt_log.txt` contained three `RT RESULT PASS` lines, readback
  `00000001`, gate values at `EN=1`, `WDATA=0`, `FS=ffffffff`,
  `PMGR=ffffffff/ffffffff/ffffffff`, `CTRL=c0040000`, `DEBUGCTRL=0`,
  `DEBUGCTRL_PLM=ffffffff`;
- after GSP initialization, live `resource0+0x21168` read `0x1` on all three
  GPUs; codec shadows read `6/0` with statuses `6/2`;
- `verify.sh --functional` returned `VERIFY PASS`, including codec encode/decode
  on every GPU;
- `tools/rt-bench/verify.sh` returned `RT FUNCTIONAL CHECK PASS (3 cards)`:
  control compute, ray-query (`hit=1`, `miss=1`, `errors=0`) and stress
  (3 rounds × 51,200 hits + 51,200 misses) on every GPU;
- repeated normal reboots re-applied the same state; `/health` stayed 200,
  links trained at `8.0 GT/s x16`, cluster SM counts remained 62/66/60, and
  the kernel reported zero `NVRM: Xid` and zero GPU/root-port AER errors.

Historical research proof (single-card test before production rollout):
`50HXUNLK-RT1.EFI` wrote `1` only to `0000:82:00.0`; `0x21168` stayed `0` on
the other two cards; ray-query and 307,200-query stress passed on that card
without Xid. All three cards were then activated and passed the same tests
before research cleanup and the later production rollout.

## Additional live validation on a three-card server (2027-01-01)

This run used Linux `7.2.9-cmp50hx`, NVIDIA open modules `610.43.03`, and NVUU
`v2.3.0-rc6` with `tpc_unlock=all-off` and `quadro=false`. The existing tuning
profile stayed active: `170 W`, `+200 MHz` core offset, and `+1000 MHz` memory
offset. The idle governor was active during the Blender test.

The combined second-stage EFI had SHA-256
`7b552d8c80127a4b68b7562811ac3b868042a1b2a0c87f347811ed856eff1c82`.
Its codec and RT logs each reported three `PASS` lines. The verifier checked
the fuse gates and live registers after GSP initialized.

| GPU BDF | Active SMs | PCIe link | NVDEC/status | NVENC/status | RT bit |
|---|---:|---|---:|---:|---:|
| `0000:03:00.0` | 58 | Gen3 x16 | `6/6` | `0/2` | `1` |
| `0000:04:00.0` | 60 | Gen3 x16 | `6/6` | `0/2` | `1` |
| `0000:06:00.0` | 60 | Gen2 x1 | `6/6` | `0/2` | `1` |

`codec-fuse/verify.sh --functional` passed H.264 and HEVC encode and decode
checks on every card. `tools/rt-bench/verify.sh` passed the control shader, a
ray-query hit/miss check, and three stress rounds per card. Each stress round
checked 51,200 hits and 51,200 misses. The checks reported zero ray errors.

The same integrated EFI was also tested from the direct `50HX Unlock` entry.
It selected `0000:03:00.0`, passed codec and RT/TTU readbacks, passed one-card
FFmpeg encode/decode and ray-query checks, and chainloaded Ubuntu. The current
Windows EFI scan handles one card per launch.

## Performance benchmarks

Blender Benchmark 4.2.0 (official CLI 3.3.0, OptiX, scenes `monster`,
`junkshop`, `classroom`; `llama-server` stopped, default clocks, PCIe Gen3
x16). The cards have 62 / 66 / 60 active SMs. Score is the sum of Cycles
samples per minute over the three scenes.

| Configuration | Score | vs RTX 2080 Ti |
|---|---:|---:|
| CMP 50 HX, 170 W default (median of 6 runs, 2 per GPU) | 2655.42 | **94.9%** |
| CMP 50 HX, 225 W maximum (median of 3 runs) | 2783.91 | **99.5%** |
| RTX 2080 Ti, public Blender Open Data median, 111 results | 2798.31 | 100% |

At 170 W the six runs span 2607.57–2755.83 (per-GPU means 2655.42 / 2667.74 /
2694.17); at 225 W the cards score 2792.28 / 2765.47 / 2783.91, 3.3–5.2%
above their 170 W means. The 225 W run reached up to 1950 MHz SM, ~227.6 W
reported board power and 59–60 °C; the limit was restored to 170 W afterwards.

The RTX 2080 Ti row is an **external** Blender Open Data reference, not a
local measurement, and its public median is not power-limit normalized
(reference VBIOS: 250 W target, 280 W maximum; partner cards vary). The
comparison is therefore a performance-class result for Cycles OptiX, not an
equal-power or per-RT-core measurement. A custom headless Vulkan ray-query
probe (`tools/rt-bench/`) measured 159–164 Mray/s per card on the earlier
reference host. The 2027-01-01 server run did not reproduce those rates.
Reproduction and benchmark commands are in
[`tools/rt-bench/README.md`](../tools/rt-bench/README.md).

### 2027-01-01 server run

This Blender Benchmark 4.2.0 run used the same three scenes and OptiX device
type. It ran once on each card. The public RTX 2080 Ti reference remains
`2798.31` from 111 results.

| GPU BDF | Active SMs | PCIe link | Score | vs public RTX 2080 Ti median |
|---|---:|---|---:|---:|
| `0000:03:00.0` | 58 | Gen3 x16 | 2926.77 | 104.6% |
| `0000:04:00.0` | 60 | Gen3 x16 | 2947.13 | 105.3% |
| `0000:06:00.0` | 60 | Gen2 x1 | 2942.97 | 105.2% |
| Median | — | — | 2942.97 | 105.2% |

The earlier 170 W reference-host result used default clocks and a different
three-card system. It does not form a controlled comparison with this run.

The short Vulkan ray-query microbenchmark did not reproduce its earlier
`159–164 Mray/s` result on this host. With the idle governor active it measured
`9.827`, `9.828`, and `2.816 Mray/s`. Clock samples showed P8 and 645 MHz during
that short workload. A forced-P0 repeat showed 840 MHz and measured `10.386`,
`10.119`, and `2.306 Mray/s`. These values do not match the prior benchmark
conditions. Keep them separate from the Blender results until we resolve this
clock difference.

## External references

- [`Cyridd/cmpunlocker` — RT-core unlock](https://github.com/Cyridd/cmpunlocker/blob/HEAD/docs/rt-cores.md):
  TU106 CMP 40HX result for `OPT_SM_TTU_EN` (`0x21168`) and Row-0/1 re-sense
  with HWiNFO, Vulkan RT extensions and 3DMark Port Royal evidence.
- [`Zagitta/gpu-unlock` PR #423](https://github.com/Zagitta/gpu-unlock/pull/423)
  and [`physicsdolphin/nv-uefi-unlocker`](https://github.com/physicsdolphin/nv-uefi-unlocker):
  Row-0/1 fuse re-sense mechanics on Turing (`DEBUGCTRL |= 0x20`,
  `FUSE_CTRL = 3`, `EN_SW_OVERRIDE=1`) and the Ada-only interpretation of
  `resense_cleared`.
- [Blender Open Data query API](https://opendata.blender.org/benchmarks/query/?compute_type=OPTIX&device_name=NVIDIA+GeForce+RTX+2080+Ti&blender_version=4.2.0&group_by=device_name&response_type=datatables)
  and [Blender Open Data about](https://opendata.blender.org/about): public
  RTX 2080 Ti OPTIX scores and the Score definition.
- [GPSnoopy/RayTracingInVulkan r6 README](https://github.com/GPSnoopy/RayTracingInVulkan/blob/r6/README.md):
  alternate public RTX 2080 Ti Vulkan RT reference used only if the primary
  Blender benchmark is unavailable.
- [TechPowerUp RTX 2080 Ti VBIOS listing](https://techpowerup.com/vgabios/279059/279059):
  reference board power target 250 W / limit 280 W, used only for the
  power-limit caveat in the external comparison.

## Limits and notes

- Tested only on three CMP 50HX `10de:1e09` cards, Linux, NVIDIA 610.43.03,
  Vulkan ray query + Blender Cycles OptiX. Windows/DXR, games, OptiX inside
  other applications, and other driver versions were not tested.
- The write depends on NVUU's Row-0/1 re-sense and open gates in the same
  boot. Another loader must provide the equivalent state; if it does not, the
  guard skips without writing and without blocking the shim chainload.
- `DEBUGCTRL_PLM` closes after GSP starts; a host-side retry cannot replace
  the pre-OS stage.
- The host RT-count patch (`02-cmp50-rt-core-count.patch`, `RT_CORE_COUNT=56`)
  remains in the kernel module; actual RT execution was verified independently
  of the counter report. `OPT_SM_TTU_EN=1` is the gate that made the SM accept
  ray-query opcodes.
- RT/TTU performance depends on active SM count (60/62/66 here), clocks, power
  limits, and memory bandwidth; see the benchmark section for measured numbers
  and reference caveats.
- AAA rendering memory bandwidth differs from an 11 GB RTX 2080 Ti; the CMP
  cards here expose 20 GB and 320-bit-class bandwidth. Cross-GPU benchmark
  comparisons are workload-specific and not a general equivalence claim.
- Secure Boot must be off or the unsigned EFI must be trusted separately.
- The earlier research prototypes (`50HXUNLK-RT1.EFI`, `50HXUNLK-RT-ALL.EFI`)
  are retained only in the local research workspace and were removed from the
  production ESP; they are not part of the public release.
