# CMP 50HX board population for one DisplayPort output (IFPD / J1)

Status: **traces confirmed present, support parts DNP — populate-only
job identified, not yet soldered.** Companion record:
`CMP50_DISPLAY_UNLOCK.md` (software path, test matrix T1–T12).

Evidence for this board (user probing, 2026-12-28): the J1 footprint
(20 pads, 6 beep to GND at DP20 GND positions 2/5/8/11/16/19) routes
inward to empty 0402 pads (AC-capacitor sites, all three sampled
lanes traced to bare pads). Q859, U824, Q849, Q850 confirmed
unpopulated. Board layout/refdes match the PG150-C03 donor (MS-V371)
base PCB (U824/Q850/Q855/Q859/J51 silkscreen in the same bracket-end
area; empty U1/STM32 footprint next to the J1 comb).

## IFPD net map (from MS-V371 Rev 6.0 GenCAD boardview SIGNALS)

| Net | GPU ball | series parts | J1 pin |
|---|---|---|---|
| IFPD_L0 / _C | G1 BV30 / BV29 | C22 / C21 0.1uF | 1 / 3 |
| IFPD_L1 / _C | G1 BU29 / BT29 | C20 / C19 0.1uF | 4 / 6 |
| IFPD_L2 / _C | G1 BT27 / BU27 | C27 / C26 0.1uF | 7 / 9 |
| IFPD_L3 / _C | G1 BV27 / BV26 | C29 / C28 0.1uF | 10 / 12 |
| IFPD_AUX_GPU / _RQ / _BYP / _CON | G1 BT20 / BU20 | Q849 (ESD FETs), C2093/C2079 0.1uF, Q850/Q847 (bypass FETs) | 15 (p) / 17 (n) |
| DP_D_HPD_C -> _R -> _R_Q -> GPIO17_IFPD_HPD | G1 BL14 (GPIO17) | R1637, C2124, R1635, C2119, Q859, R1638, R1645 | 18 |
| DP_PWR | — | U824 switch, R1613 OC-set, R1572/C2090 EN divider | 20 |
| DP_MODE_C / DP_CEC | — | R1616/R1617/Q855/Q854/R1630/R1633/R4001/C2101; R1615 | 13 / 14 |

## Population list

Essential (function):

| Refdes | Value / part | Pkg | Notes |
|---|---|---|---|
| J1 | DP receptacle VWV33640102 (donor) or footprint-exact DP20 SMT | SMT | **measure footprint first** (20 pads, pitch, shell tabs); harvest from a dead 2080 Ti if unsure |
| C19–C22, C26–C29 | 0.1uF | 0402 | main-lane AC coupling, 8x |
| C2079, C2093 | 0.1uF | 0402 | AUX AC coupling |
| Q847, Q849, Q850 | 2N7002DW dual N-FET | SOT363/SC70-6 | AUX ESD + bypass switches; bodge fallback: wire jumpers pad-to-pad (RQ->BYP per leg), ESD lost |
| Q859 | MMBT3904WT1G | SOT323 | HPD level shift (3.3V sink -> 1.8V GPIO, active-low) |
| R1635, R1638 | 100k | 0402 | HPD divider/base pulldown |
| R1637 | 0 ohm | 0603 | HPD series (donor 0R is a configuration option) |
| R1645 | 10k | 0402 | GPIO17 pullup to 1V8_AON |
| C2119, C2124 | 220pF COG | 0402 | HPD debounce |
| U824 | GS7615STDB-R power switch | SOT23-5 | DP_PWR; bodge fallback: 1A polyfuse from 3V3 rail to U824.1 pad |
| R1613 | 10k | 0402 | U824 OC-set (1.0A) |
| R1572, C2090 | 49.9k, 0.1uF | 0402 | PS_DP_PWR_EN divider from NV3V3 |
| C2097 | 0.1uF | 0402 | DP_PWR out decoupling |
| C14, C15 | 10uF | 0805 | DP_PWR bulk (C15 at connector) |
| C2099 | 0.1uF | 0402 | at connector |
| C2092 | 0.1uF | 0402 | U824 in decoupling |
| Q854, Q855 | MMBT3904WT1G | SOT323 | MODE/bypass-gate control |
| R1630, R1633, R4001 | 100k | 0402 | MODE network |
| R1616 | 10k | 0402 | MODE sense from J1.13 |
| R1617 | 1M | 0402 | MODE pull |
| C2101 | 10nF | 0402 | MODE node |
| C2096 | 10nF | 0402 | DP_AUX_PROT decoupling |

Check-and-populate if empty on this board: R1609, R1610, R1611, R17
(100k AUX pulldowns), R1615 (5.1M CEC), D819/D820 (ESD diodes,
optional), C2094/C2104 (0.1uF DP_PWR), C16 (22uF), C23/C30/C32/C37
(330uF polymer shared-rail bulk — large; populate at least C16 +
one 330uF if the rail pads are empty).

## Procedure

1. Pre-checks (unpowered): confirm the remaining lane traces beep
   J1 pad -> AC-cap pad (3 of 8 already verified); note any pad
   that beeps to GND unexpectedly (short) before soldering.
2. Clean pads/flux; solder smallest parts first (0402/SOT323/SOT363
   with tweezers + hot air or fine iron under microscope), U824,
   then J1 last (hot air, shield nearby plastic; mid-mount SMT —
   watch solder paste volume on shell tabs).
3. Bracket: cut the DP opening in the blank bracket plate aligned
   to J1 shell (donor bracket DP cutout position); deburr, insulate
   any bare metal edge near the connector shell (tape folds).
4. Post-solder inspection (unpowered): no shorts J1 pin-to-pin or
   pin-to-shell except GND pins (2/5/8/11/16/19); DP_PWR (pin20)
   not shorted to GND (cap charging will read low-then-rising);
   HPD net continuity J1.18 -> R1637 -> Q859 base; GPIO17 net
   Q859 collector -> pullup.
5. Software for the lit test: vbios = T12 configuration **plus the
   donor GPIO17 HPD entry** (generator: full patch minus
   `--skip-bitu --skip-pmc`, GPIO patch ON, no donor transplant),
   registry `vbios` chain as before, display-write EFI (replay),
   GSP on. DP cable + monitor connected **before** boot (HPD
   asserted at driver init). Expected ladder: device OK ->
   monitor detected -> EDID -> training at RBR/HBR -> 1080p60 ->
   higher rates/resolutions.
6. Rollback at any point: remove the registry `vbios` value and
   restore the production EFI (files in `C:\cmp50hx-backup-20261227\`).

## Risks

- Connector footprint mismatch is the main mechanical risk: verify
  pad pitch/rows/shell-tab positions against the donor boardview
  J1 shape (`CON_DP_020_SMT_RA_F_B`) before ordering/harvesting.
- Hot-air work near the 20GB memory mod and GPU-adjacent plastics:
  shield, keep temps moderate, work in short bursts.
- A shorted DP_PWR (U824 bodge) can take down the 3V3 rail: fuse
  the bodge (1A polyfuse) and double-check U824 pinout before power.
- HPD circuit errors (wrong transistor pinout SOT323) read as
  permanent "no display" — verify Q859 orientation against the
  schematic (1=B, 2=E, 3=C) before powering.
