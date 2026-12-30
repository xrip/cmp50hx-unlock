# CMP 50HX unlock
**Measured vs fully locked stock: +3,064% FP32 and +2,741% DP4A with the standard EFI unlock.**

**PCIe Gen3: 2.5→8.0 GT/s (2,500→8,000 MT/s), +220% per lane on two cards.**
**PCIe Gen2: 2.5→5.0 GT/s (2,500→5,000 MT/s), +100% on the capped card.**

That single-card OpenCL A/B measured FP32 from 0.427 to 13.512 TFLOPS and DP4A from 1.689 to 47.984 TIOP/s. It used the repository EFI path. It did not use NVUU all-off. We do not have a same-benchmark fully-stock result for the combined TPC and Gen3 path. See the [stock-to-EFI A/B report](efi-unlock/runs/20260910-ab-stock-vs-efi.md).

## What is this?

This repository builds and installs patched NVIDIA 610.43.03 open kernel modules for CMP 50HX cards with TU102 GPUs. It also contains EFI unlock tools and Linux PCIe trainers.

## What do I get?

- Performance unlock: full-speed FP32 and DP4A on active SMs.
- TPC unlock: the NVUU all-off path can expose healthy disabled TPCs. The tested cards reported 58 to 60 SM.
- PCIe unlock: the trainer selects the highest generation that the GPU and upstream port both support. It checks training per card and falls back when needed.
- ReBAR: 16 GiB by default, with an optional 32 GiB setting.
- 20 GB boards: the driver supports dynamic WPR ranges and passed tests with four 20 GB cards.
- P2P: the driver reports `OK` for tested card pairs. We did not run a transfer benchmark.
- RT count: supported APIs report 56 RT cores. The tested CMP path does not execute RT instructions.

### Other items

- The CUDA profiler gate patch builds, but it has no live test with a stock profiler.
- The display-output probe is optional and experimental.
- The idle governor and `cmp-tune` profiles manage power and clocks. They do not unlock hardware.

## Maximum SM count and PCIe speed

The full TU102 design contains 72 SM. NVIDIA's [Turing whitepaper](https://images.nvidia.com/aem-dam/en-zz/Solutions/design-visualization/technologies/turing-architecture/NVIDIA-Turing-Architecture-Whitepaper.pdf) gives this die-level count. It is not a verified CMP 50HX unlock result.

The highest NVUU all-off result tested on CMP 50HX cards is 60 SM. The tested cards exposed 58, 60, and 60 SM. Treat 60 as the best verified result for this route, not a guarantee for every card. The tested path did not enable the fully disabled GPC.

The Linux trainer chooses the maximum PCIe generation that both sides advertise. It verifies training on each card. It keeps a card at Gen2 when its GPU or upstream port cannot train at Gen3.

## Measured on one test system

This SGEMM table measures the TPC increment over an already compute-unlocked 56-SM baseline. It is not a fully stock-to-combined comparison.

The test used three CMP 50HX cards, NVIDIA 610.43.03, kernel 7.2.9-cmp50hx, and a 170 W power limit. The benchmark used FP32 SGEMM at N=8192.
The stock-driver test reported PCIe Gen1 at 2.5 GT/s (2,500 MT/s) per lane. The combined test reached 8.0 GT/s (8,000 MT/s) on two cards and 5.0 GT/s (5,000 MT/s) on the upstream-limited card. These are raw per-lane link rates, not application bandwidth.

| GPU BDF | SMs | PCIe link | Rate per lane | 56-SM compute-unlocked baseline | Combined median | Change |
|---|---:|---|---|---:|---:|---:|
| `0000:03:00.0` | 58 | Gen3 x16 | 8.0 GT/s / 8,000 MT/s | 12.285 TFLOPS | 12.757 TFLOPS | +3.84% |
| `0000:04:00.0` | 60 | Gen3 x16 | 8.0 GT/s / 8,000 MT/s | 12.004 TFLOPS | 12.667 TFLOPS | +5.52% |
| `0000:06:00.0` | 60 | Gen2 x1 | 5.0 GT/s / 5,000 MT/s | 12.854 TFLOPS | 13.535 TFLOPS | +5.30% |
| Mean | — | — | — | 12.381 TFLOPS | 12.986 TFLOPS | +4.89% |

The `0000:06:00.0` upstream port supports only Gen2 x1. The SMID probe found 58, 60, and 60 unique SMIDs. The FMA probe found zero mismatches.

The +4.89% mean is incremental over an already compute-unlocked 56-SM baseline. It is not the total gain from fully stock to the combined path.

## Quick install

### Linux combined TPC and PCIe path

1. Clone this repository and run the source installer:

   ```bash
   git clone https://github.com/xrip/cmp50hx-unlock.git
   cd cmp50hx-unlock
   sudo bash install.sh --idle-governor
   ```

2. Install the RC6 EFI loader from [nv-uefi-unlocker](https://github.com/physicsdolphin/nv-uefi-unlocker). Set `tpc_unlock=all-off` and `quadro=false`. This repository does not install NVUU.
3. Follow the [Linux Gen3 guide](docs/LINUX-GEN3.md) to replace the Gen2 service with the Gen3 trainer.
4. Put the NVUU EFI entry first in `BootOrder`. Keep `50HX Unlock` second as the fallback.
5. Reboot. Do not unload and reload the NVIDIA modules after the EFI writes.

The source installer includes the guarded TPC handoff and Gen3 RM options. Published `.run` packages need a new release to include these changes.

### Windows standard install

Use the [latest Windows release](../../releases/latest). The combined NVUU TPC and Linux PCIe path is not verified on Windows.

## Detailed documents

- [Combined Linux TPC and PCIe procedure](docs/LINUX-GEN3.md#combined-tpc-and-pcie-validation)
- [Patch history and evidence](docs/CMP50HX.md)
- [SM and fuse research notes](findings.md)
- [Repository EFI unlock](efi-unlock/README.md)
- [20 GB card support](docs/20GB.md)
- [P2P setup](docs/P2P.md)
- [Patch source](patches/cmp50hx/)
- [Russian README](README.RU.md)
