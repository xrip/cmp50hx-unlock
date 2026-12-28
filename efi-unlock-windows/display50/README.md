# CMP 50HX display software-VBIOS generator

`patch_cmp50_vbios.py` builds the Windows registry `vbios` override
image that enables one DisplayPort output (IFP_D, donor entry) on the
NVIDIA-reference CMP 50HX (10de:1e09 / 10de:1554). Modelled on
Cyridd/cmpunlocker v3.2.1 V19; values transplanted from a retail
PG150-C03 RTX 2080 Ti BIOS (MSI NV371MH.106) parsed with envytools.
Research record: `../../docs/research/CMP50_DISPLAY_UNLOCK.md`;
board population list: `../../docs/research/CMP50_BOARD_POPULATION.md`.

**Never flash the output to SPI.** It is loaded only via the driver
class-key registry value `vbios` (REG_BINARY, the ROM image chain
extracted with `--chain-out`).

## Usage

Input: the 1 MiB PROM dump the unlock EFI writes to `\50hx_vbios.bin`
on the ESP (BAR0+0x300000 readback; the generator pins the exact
stock SHA-256 and every patched byte — a different dump is refused).

```bash
# known-good headless configuration (test T12) + lit-test variant:
python3 patch_cmp50_vbios.py -i 50hx_vbios_stock.bin -o override.bin \
    --skip-bitu --skip-pmc \
    --chain-out override_chain.bin
# --skip-bitu is mandatory: repointing BIT 'U' (TMDS script) is a proven
# POST_START poison on TU102. Omit --skip-gpio for the lit test (donor
# GPIO17 HPD entry), add --donor donor.rom for the DEVINIT transplant
# fallback variant, --verify <dump> re-checks a generated image.
```

## What it patches (legacy image only, checksum re-fixed)

DCB count 0->1 with the donor DP entry, connector count 0->1 with
the donor connector word, BIT 'd' root pointer -> stock CMP DP
script, DP header byte + levels table -> donor, DP
before_link_training/link-speed immediates -> donor values, HPD
GPIO entry -> donor (unless `--skip-gpio`), DEVINIT PMC byte and
DispPLL/UPHY transplant (only with `--donor`; not needed for the
known-good config). `--minimal` and `--skip-*` flags reproduce the
T9–T12 bisect variants.

## Lit-test deployment (after board population)

1. Deploy `efi-unlock/50HXUNLK_DISPLAY_WRITE.EFI` (`build.sh
   --display-write`) to `\EFI\50HX\50HXUNLK.EFI` on the ESP
   (production backup first, hash-verify after copy).
2. Set the chain bytes as REG_BINARY `vbios` under the adapter's
   class key (`...\{4d36e968-e325-11ce-bfc1-08002be10318}\00NN` for
   the 1E09 device), `EnableGpuFirmware=1`, no `RmDisableGspLoad`.
3. Connect the monitor by DP **before** boot, cold-boot, then check
   device status / `nvidia-smi` / Windows display settings.
4. Rollback: delete the `vbios` value, restore the production EFI.
