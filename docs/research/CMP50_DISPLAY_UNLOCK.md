# CMP 50HX display-output unlock research (TU102)

Status: **software path proven headless on hardware 2026-12-27/28 (L)
— test T12 config**: PDISP revived (`FE_CLASSES=0xC5700400`, 4 HEAD +
4 SOR + 8 WINDOW, SOR caps `0x0B004B00`, `FUSE_WDATA=0`), Windows driver
starts with the registry software-VBIOS override (donor DCB, BIT 'd'
only — BIT 'U' kept NULL, see test matrix below), compute unaffected.
Remaining: board population (traces confirmed present, parts DNP —
see `CMP50_BOARD_POPULATION.md`) and the first lit test with a real
sink. The probe is opt-in and inert by default.

Live snapshot/readback evidence from the three test boots this card
(gates in the display payload read back `0xFFFFFFFF` on TU102; the
shadow values matched the common-Turing layout exactly before any
write — `OPT_DISPLAY_DISABLE=1`, `CTRL_OPT_DISPLAY=1`, STATUS `1/0xF`,
DEFECTIVE/DISABLE_CP already 0):

```text
[dispprobe] RESULT READY pdisp-alive classes=c5700400 hwcap=00000f0f/000000ff wdata=00000000
[dispprobe] post-pulse pdisp classes=c5700400 ipver=04000000 hwcap=00000f0f/000000ff swcap=00000000 uphyplm=0000008f sorcap=0b004b00/0b004b00/0b004b00/0b004b00
```

Still missing for a picture: DispPLL/UPHY calibration replay + SW_SYS_CAP
mirror (EFI stage, donor DEVINIT data), a DCB-bearing software VBIOS
override, and the physical connector path (phase 3 board inspection).

Method reference: Cyridd/cmpunlocker v3.2.x display stage for the ASUS
CMP 40HX (TU106), adapted from cat3399/cmp40hx-display-unlock, plus
physicsdolphin/nv-uefi-unlocker's Turing gate list (ssdiag). The 40HX
result does **not** transfer automatically: its connectors were already
populated on the board, and its fuse offsets are TU106 evidence. Every
TU102 address below is marked with its evidence class.

Evidence classes (project convention): **S** = seen in source we build
against, **I** = IDA/firmware or published-register evidence, **L** =
live hardware result in this project, **A** = analogue from a sibling
chip (TU106/TU104), requires on-card verification.

## Target card (GPU-Z 2.71.0, user-supplied 2026-12-27)

| Field | Value | Reading |
|---|---|---|
| Name | NVIDIA GeForce RTX 2080 Ti | spoofed/patched-INF name; shaders below prove it is a CMP die |
| GPU | TU102 A1, 754 mm² | TU102-100 CMP silicon |
| BIOS | 90.02.60.00.1A (UEFI) | CMP-lineage version, not a retail 2080 Ti BIOS (retail PG150 BIOSes differ) |
| Subvendor / Device ID | NVIDIA, `10DE:1E09 - 10DE:1554` | NVIDIA reference board (PG150 SKU 100 lineage), the subsystem this project validates |
| Shaders / ROP-TMU | 3584 / 80-224 | genuine CMP 50HX counts (56 SM), not a 2080 Ti (4352) |
| Memory | 20195 MB GDDR6 (Samsung), 320-bit | 20 GB mod on the stock 320-bit layout |
| Bus interface | PCIe x16 3.0 @ x16 3.0 | lanes soldered + Gen3-trained (not Gen1 x4 stock) |
| Driver | 616.92 / Win10 x64, beta signature | patched-INF driver stack, consistent with the compute/Gen3 unlock |

Consequences for the display work: the board is the NVIDIA reference
PG150 family — the donor for DCB/DEVINIT work is a retail PG150-C03
RTX 2080 Ti. The 20 GB memory mod means the stock VBIOS memory/power
tables must be preserved; only display tables may be patched, and only
via the software `vbios` registry override (Cyridd V19 pattern), never
by flashing a retail BIOS.

## Why the 40HX recipe only partly transfers

| Aspect | CMP 40HX (proven) | CMP 50HX (this card) |
|---|---|---|
| Connectors on PCB | populated (J5 DVI-D, J1 DP) | absent; blank bracket — footprint/trace question is open (phase 3) |
| Display gate | 7 PLM gates, shadows cleared, PDISP revived headless | same gate *pattern* expected; TU102 shadow/status verification is exactly what the phase-2 probe measures |
| PDISP alive value | `0x610000 = 0xC5700400` (NVC570_DISPLAY) | TU102 class list also carries `NVC570_DISPLAY`; published TU102 `FE_CLASSES_0` init is `3312452608 = 0xC5700400` (**I**) |
| VBIOS | V19 software override from stock dump | same mechanism planned, DCB from PG150-C03 donor |
| DEVID swap | fuse swap to 1F07/1F06 works | local TU102 evidence is negative for the driver-local alias (still `DISPLAY_ENABLED=0`, `docs/CMP50HX.md`); fuse-level swap is *not* assumed |

## Register map used by the probe

TU102-published (NVIDIA open-gpu-doc `tu102/dev_display_withoffset.ref.txt`,
**I**): `PDISP_FE_CLASSES 0x610000`, `FE_IP_VER 0x610018` (major 4 init),
`HW_SYS_CAP 0x610060`, `HW_SYS_CAPB 0x610064`, `FE_SW_SYS_CAP 0x640000`,
`CMGR_UPHY_CFG_SEC_PRIV_LEVEL_MASK 0x611744`. STATUS fuse pair
`0x21C04/0x21C08` is the Maxwell–Turing common location (**S/I**, also
this project's probe set, `docs/CMP50HX.md:2266`).

Common-Turing analogue (**A**, TU106-proven + ssdiag Turing table,
readback-verified with restore in the probe):

| Register | BAR0 | TU106 value on CMP 40HX |
|---|---|---|
| OPT_DISPLAY_DEFECTIVE | 0x215D8 | cleared |
| OPT_DISPLAY_DISABLE_CP | 0x2124C | cleared |
| OPT_DISPLAY_DISABLE | 0x2137C | cleared |
| OPT_DISP_HEAD_DISABLE | 0x21418 | snapshot only in v1 |
| OPT_HDMI_DISABLE | 0x21318 | snapshot only in v1 |
| CTRL_OPT_DISPLAY | 0x21804 | cleared |
| CTRL_OPT_DISP_HEAD | 0x21808 | cleared (was already 0) |
| FLOORSWEEP_PLM | 0x210DC | gate, closed value `0xFFFFFF8F` |
| PMGR_E5C4_PLM / E2B0 / E2B4 | 0xE5C4 / 0xE2B0 / 0xE2B4 | gates, closed `0xFFFFFFCF/CC/CF` |

PMGR devinit writes (analogue set, readback-verified): `0xE5C8=1`,
`0xE2E0=0xFFFFFFFF`, `0xE2E4=0xFFFFFFFF`, `0x118FBC=0`. PDISP pulse:
`NV_PMC_ENABLE (0x200)` bit 30 clear → set. Danger zones from the 40HX
work are **not** touched: `0xE1B8`, `0xE288`, `0x132A00`, `0x610800`.

## Probe implementation (`efi-unlock/`)

- `patch_v67_display_gates.py` — generalizes `patch_v67_gen3_gates.py`:
  inserts six writer blocks (the two hardware-proven Gen3 gates +
  FLOORSWEEP_PLM + three PMGR gates) into the V67 ROP chain. Verified
  offline: stock prefix and F900 frame byte-identical, all block slots
  asserted, WPR2-HI lands shifted at `0xBB88+0x120`.
- `build.sh --display` — embeds that payload and writes
  `50HXUNLK_DISPLAY.EFI`. Default build unchanged (Gen3 payload only;
  verified the display block bytes are absent from the default binary
  and present in the display binary).
- `unlock50x_v1.c: u40x_display_probe()` — runs after
  `u40x_gen3_fuse_clear()` (which leaves `EN_SW_OVERRIDE=1`). Load
  options (exact tokens, existing opt-in pattern):
  - `dispsnap`: read-only snapshot to `\50hx_log.txt`, zero writes,
    safe on any build.
  - `dispprobe`: snapshot + shadow clear + PMGR devinit + PDISP pulse.
    Refuses to write unless all four display gates read back
    `0xFFFFFFFF` (i.e. the display payload actually ran), EN=1 and
    `FUSE_WDATA==0`. Every write is readback-verified; any failure
    restores all originals and closes the gates. Invariants:
    `FUSE_WDATA` stays 0, `CMD_WRITE` never issued, gates closed on
    every exit path.

Result lines in the ESP log (grep `dispprobe`):

| Line | Meaning |
|---|---|
| `RESULT SNAPSHOT_ONLY` | `dispsnap` done; baseline recorded |
| `RESULT SKIP gates-open=0 ...` | wrong binary (no display payload) or `nogen3` used |
| `shadows NOT-EFFECTIVE` | TU102 shadow offsets differ or PLM path dead → redesign from the snapshot diff, do not blind-retry |
| `pmgr-devinit FAIL` | PMGR analogue set wrong for TU102 → restore happened; needs TU102 PMGR map |
| `RESULT READY pdisp-alive classes=0xc5700400...` | **GO**: PDISP silicon revives headless; shadows stay cleared this boot |
| `RESULT NO-GO pdisp-dead classes=0xbadf....` | shadows cleared but PDISP did not latch (compare the historical RT-fuse audit in `docs/CMP50HX.md`; the explicit Row-0/1 re-sense later enabled RT, see `docs/RT_UNLOCK.md`) |

## Hardware test campaign (2026-12-27/28, agent-driven via WSL interop)

All tests ran on the target card itself: the agent machine is WSL on
the same Windows host (admin PowerShell interop, ESP mounted at `Z:`).
Deployment pattern per test: back up production
`\EFI\50HX\50HXUNLK.EFI` to `C:\cmp50hx-backup-20261227\` (+ SHA-256
verify), copy the test EFI over it, optionally set the driver-class
registry `vbios` value (key `...\{4d36e968-...}\0003`, the `1E09`
device), `shutdown /r`, then read device status + `\50hx_log.txt`.
Note: the project's logon task re-sets `EnableGpuFirmware=1` after
every logon, so GSP-off tests must set it to 0 immediately before
rebooting. Production config was restored after the campaign
(prod EFI `f1e8ad24…`, no `vbios` value, `EnableGpuFirmware=1`).

| Test | EFI | registry vbios | GSP | Result |
|---|---|---|---|---|
| snap | display-snap build | — | on | snapshot only, as designed |
| write | display-write build | — | on | **READY** (PDISP alive, driver OK) |
| T1 | write | v1 (BIT ptrs+hdr/levels+GPIO donor) | on | POST_START fail |
| T2 | write | v1.1 (GPIO stock) | off | fail |
| T2b | prod | v1.1 | on | **OK** (no PDISP wake) — chain/DCB format accepted |
| T3 | write+replay | v1.1 | on | fail (replay executed: PLL LOCKED, UPHY done) |
| T4 | write+replay | v1.1 | off | fail |
| T5 | write+replay | v2 (+DP script immediates) | off | fail |
| T6 | write+replay | v3 (+DEVINIT PMC byte) | off | fail |
| T7 | write+replay | v4 (+DEVINIT DispPLL/UPHY transplant) | off | fail |
| T8 | write+replay | v5 (v4+GPIO donor) | off | fail |
| **T9** | write+replay | **v0 minimal (DCB+CONN only)** | on | **OK** |
| T10 | write+replay | v0 + BIT d/U ptrs | on | fail |
| T11 | write+replay | v0 + BIT d ptr | on | **OK** |
| **T12** | write+replay | **v0 + BIT d + hdr/levels + DP immediates** | on | **OK — current known-good** |

Driver failure signature on the failing boots: PnP
`CM_PROB_FAILED_POST_START`, DxgKrnl-Admin 457 "Miniport driver
failed to start device with status 0xC000009A", no nvlddmkm events.

Conclusions:
- The override **chain format and DCB/CONN transplant are accepted**
  by the TU102 driver (T2b, T9).
- **BIT 'U' (TMDS script pointer) is the poison**: repointing it makes
  the driver execute the gutted CMP TMDS script during display init
  and fail POST_START. BIT 'd' (DP_INFO) repointing is safe (T11).
- DEVINIT PMC byte (T6), DispPLL/UPHY transplant (T7), GPIO donor
  (T8), GSP-off (T2/T4/T5) are each neither necessary (T9–T12 pass
  without them) nor sufficient. The EFI DispPLL/UPHY replay is kept
  in the write build (harmless, and likely needed once a sink drives
  link training after the driver's own DEVINIT reset sequence).

Known-good headless configuration (T12): display-write EFI
(`build.sh --display-write`, shadows+PMGR devinit+pulse+replay,
gates closed, `FUSE_WDATA=0`) + registry `vbios` = chain of
`patch_cmp50_vbios.py --skip-gpio --skip-bitu --skip-pmc` output
(DCB[0] = donor DP entry `02800f66/04600020`, CONN[0] = `00020046`,
BIT 'd' -> CMP DP script, DP hdr byte 0x28, donor DP levels, DP
before_lt/link-speed immediates; BIT 'U' left NULL, GPIO17 stock,
DEVINIT untouched) + GSP on (`EnableGpuFirmware=1`).

## Phase 3: IFPD DisplayPort path inventory (PG150-C03, MS-V371 schematic p.28)

DCB[0] (donor) is IFP_D: TU102 balls `IFPD_TXD0..3/TXC/AUX` via
`IFPD_L0..L3_C` AC caps to connector **J1** (VWV33640102/SNW-ZDM0820-AAB
DP receptacle): ML_Lane0p/n = pins 1/3, Lane1 = 4/6, Lane2 = 7/9,
Lane3 = 10/12, AUX_CHp/n = 15/17, Hot_Det = 18, DP_PWR = 20,
PWR_RTN/GND = 19/2/5/8/11/16, MODE = 13 (`DP_MODE_C`), CEC = 14
(R1615 5.1M to GND).

Support components on the donor board:
- Main lanes: 0.1uF AC caps per pair (0402) between GPU and J1.
- AUX: C2079/C2093 0.1uF AC caps; ESD/bypass FETs Q849A/B,
  Q847A/B, Q850A/B (2N7002DW, `DP_AUX_PROT` bias C2096 10nF);
  R1609 + R17 100k pulldowns on the GPU-side AUX nets.
- HPD ("Hotplug Detection"): J1.18 -> R1637 0ohm, C2119/C2124
  220pF to GND -> R1635 100k -> Q859 (MMBT3904WT1G) base,
  R1638 100k base-GND; collector -> `GPIO17_IFPD_HPD` with
  R1645 10k pullup to 1V8_AON, emitter to GND. (Sink HPD is 3.3V;
  the transistor shifts it to the 1.8V GPIO domain, active-low —
  matches the donor GPIO17 entry `11520044bf01` IN NEG.)
- DP_PWR: 3V3 -> U824 GS7615STDB-R power switch (R1613 10k OC-set
  for 1.0A, enable divider R1572 49.9k/C2090 from NV3V3) ->
  C2097 0.1uF + C14 10uF (+ shared 330uF polymer rail caps) ->
  J1.20 with C15 10uF + C2099 0.1uF at the connector.

Boardview coordinates (MS-V371 Rev 6.0 GenCAD, mils; board X
-1460..8891, Y -175..4058, bracket edge at min X): connectors J1
(-1340,3130), J2/J6 (-1340,2240), J3 (-1340,1350), J4/J5 (-1340,460)
along the bracket edge from the power end. J1 (IFPD DP) is the first
connector from the top edge (~24 mm from it). Lane AC caps C22/C21
(L0), C20 (L1), C27 (L2), C29 (L3) at X~-710..-770, Y 2804..3061
(~15 mm inside the bracket edge from J1). AUX: C2093 (-787,2913),
C2079 (-646,2913), FETs Q849 (-768,2843), Q850 (-787,2982),
Q847 (-646,2982), pulldowns R1609 (-839,2752), R17 (-658,2895).
HPD cluster: Q859 (-1167,3057), R1635 (-1099,3081), R1637
(-1148,3148), R1638 (-1157,2982), C2119 (-1083,3177), C2124
(-1210,3170), R1645 (-1250,3122). DP_PWR: U824 (-744,2705),
R1613 (-854,2685), C2097 (-854,2654), C15/C2099 at the connector.
GPU-side nets: IFPD_L0..L3 = G1 BV30/BU29/BT27/BV27,
IFPD_AUX_GPU = G1 BT20, GPIO17_IFPD_HPD = G1 BL14.

User board photos (2026-12-28, `artifacts/donor-work/board_photos/`):
CMP-board silkscreen refdes in the bracket-end area match the donor
layout (U824, Q850/Q855, Q859, J51 on the back; connector-footprint
pad combs + empty 0402 pads along the front bracket edge), consistent
with the same PG150 base PCB. Still to confirm by straight-on macro
photos of the front bracket edge + continuity probing: which comb is
J1/IFPD, whether lane/AUX traces run footprint -> AC-cap pads, and
which support parts are populated vs DNP on this board. If traces
exist, the job is population + connector + bracket. If not, bodge
wiring from accessible vias can only target RBR/HBR-class rates
(1080p60 goal), not HBR2/HBR3.

## Risks

- MMIO mistakes can hang the GPU bus until a full power cycle
  (documented on TU106); the probe's candidates are snapshot-diffable
  and every write is verified + restored, but a first `dispprobe` run
  should still be treated as a hardware experiment with a cold-boot
  recovery ready.
- No public TU102 display-unlock precedent exists; the headless
  software path above is now proven on this card (T12), but a lit
  picture through a real connector + sink link training is not yet
  demonstrated — the gutted CMP TMDS script (BIT 'U' kept NULL) and
  the untested HPD/AUX physical layer remain the open risks before
  soldering.
