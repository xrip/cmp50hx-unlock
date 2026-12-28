# Findings

## EFI signing and Secure Boot

The unlock EFI is launched directly by firmware, so Secure Boot checks its
signer against UEFI `db`; MOK alone does not authorize this boot entry. A
signature table confirms that an image is signed, but only firmware can confirm
that the signer is trusted. Signing the EFI does not sign the patched Linux
kernel modules, which need their own trusted signature.

Evidence: [Cyridd/cmpunlocker Secure Boot guide](https://github.com/Cyridd/cmpunlocker/blob/main/windows/README.md#secure-boot) and this project's direct `efibootmgr` EFI entry.

## Display output (TU102 CMP 50HX) — software path proven headless

The CMP 50HX's PDISP block is fuse-disabled, not absent. The 6-gate
Booter-ROP payload variant (`efi-unlock/build.sh --display-write`)
opens FLOORSWEEP_PLM + PMGR gates, the EFI clears the display fuse
shadows (`STATUS_OPT_DISPLAY` 0x21C04 -> 0), pulses
`PMC_ENABLE.PDISP` and replays the donor DispPLL/UPHY init; PDISP
revives as `NVC570_DISPLAY` (4 HEAD + 4 SOR + 8 WINDOW, live-verified).
With a registry software-VBIOS override (donor PG150 DCB for one DP
connector, BIT 'd' DP scripts repointed + immediate patches, BIT 'U'
TMDS pointer left **NULL** — repointing it is a proven POST_START
poison) the Windows driver starts and compute is unaffected.

Full test matrix (T1–T12), known-good configuration, the PG150-C03
IFPD schematic inventory and the board-population list:
[`docs/research/CMP50_DISPLAY_UNLOCK.md`](docs/research/CMP50_DISPLAY_UNLOCK.md),
[`docs/research/CMP50_BOARD_POPULATION.md`](docs/research/CMP50_BOARD_POPULATION.md),
generator in [`efi-unlock-windows/display50/`](efi-unlock-windows/display50/).
Remaining step: populate J1 + support parts on the board (traces
confirmed present, parts DNP) and run the lit test with a monitor.
