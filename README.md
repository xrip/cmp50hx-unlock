# CMP 50HX unlock

Telegram community https://t.me/cmp50hx

**Stock unlocks off → full unlock, same overclock: +3256% FP32 (33x) and +2592% DP4A (26x) across three cards.**

**PCIe Gen3: 2.5→8.0 GT/s (2,500→8,000 MT/s), +220% per lane on two cards.**
**PCIe Gen2: 2.5→5.0 GT/s (2,500→5,000 MT/s), +100% on the card capped at x1.**

The three-card OpenCL A/B measured mean FP32 from 0.421 to 14.127 TFLOPS and DP4A from 1.663 to 44.755 TIOP/s. Both runs used 170 W, a +0 MHz core offset, and a +1000 MHz memory offset. The stock run used the stock driver and no unlock path.

## What is this?

This repository builds and installs patched NVIDIA 610.43.03 open kernel modules for CMP 50HX cards with TU102 GPUs. It also contains EFI unlock tools and Linux PCIe trainers.

## What do I get?

- Performance unlock: full-speed FP32 and DP4A on active SMs.
- TPC unlock: the NVUU all-off path can expose healthy disabled TPCs. The tested cards reported 58 to 60 SM.
- PCIe unlock: the trainer selects the highest generation that the GPU and upstream port both support. It checks training per card and falls back when needed.
- ReBAR: 16 GiB by default, with an optional 32 GiB setting.
- 20 GB boards: the driver supports dynamic WPR ranges and passed tests with four 20 GB cards.
- P2P: `nvidia-smi` reports `OK` for every peer pair on the test host. We did not measure peer transfer speed.
- RT/TTU: the optional pre-OS second stage enables the hardware RT engines
  (`OPT_SM_TTU_EN`, `0x21168`) after an NVUU all-gates boot; Vulkan ray-query
  executes and Blender 4.2 OptiX reaches 94.9% of the public RTX 2080 Ti
  median at 170 W (99.5% at 225 W). See the [RT guide](docs/RT_UNLOCK.md).
- NVDEC/NVENC: the same optional pre-OS second stage activates the single
  NVDEC0 and NVENC0 on TU102 after NVUU. See the
  [NVDEC/NVENC guide](docs/NVDEC_NVENC_UNLOCK.md).

### Other items

- The CUDA profiler gate patch builds, but it has no live test with a stock profiler.
- The display-output probe is optional and experimental.
- The idle governor and `cmp-tune` profiles manage power and clocks. They do not unlock hardware.

## Maximum SM count and PCIe speed

The full TU102 design contains 72 SM. NVIDIA's [Turing whitepaper](https://images.nvidia.com/aem-dam/en-zz/Solutions/design-visualization/technologies/turing-architecture/NVIDIA-Turing-Architecture-Whitepaper.pdf) gives this die-level count. It is not a verified CMP 50HX unlock result.

The highest NVUU all-off result tested on CMP 50HX cards is 60 SM. The tested cards exposed 58, 60, and 60 SM. Treat 60 as the best verified result for this route, not a guarantee for every card. The tested path did not enable the fully disabled GPC.

The Linux trainer chooses the maximum PCIe generation that both sides advertise. It verifies training on each card. It keeps a card at Gen2 when its GPU or upstream port cannot train at Gen3.

## Measured on one test system

This A/B compared the stock driver and boot path with the full unlock path. Both runs kept the same overclock: 170 W, +0 MHz core, and +1000 MHz memory.

| GPU BDF | SMs (stock → unlock) | PCIe link (stock → unlock) | FP32 TFLOPS (stock → unlock) | DP4A TIOP/s (stock → unlock) |
|---|---:|---|---:|---:|
| `0000:03:00.0` | 56 → 58 | Gen1 x16 → Gen3 x16 | 0.419 → 13.783 | 1.649 → 43.857 |
| `0000:04:00.0` | 56 → 60 | Gen1 x16 → Gen3 x16 | 0.417 → 14.132 | 1.649 → 44.394 |
| `0000:06:00.0` | 56 → 60 | Gen1 x1 → Gen2 x1 | 0.427 → 14.465 | 1.690 → 46.013 |
| Mean | — | — | 0.421 → 14.127 (+3,256%) | 1.663 → 44.755 (+2,592%) |

The test used three CMP 50HX cards, NVIDIA 610.43.03, kernel `7.2.9-cmp50hx`, and ProjectPhysX OpenCL-Benchmark at commit `088a4533ab92df18173ba73fa576b3e15d09a16d`. See the [full test method and PCIe notes](docs/LINUX-GEN3.md#full-stock-to-full-unlock-opencl-test).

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

### Optional NVDEC/NVENC + RT/TTU activation

TU102 has one NVDEC and one NVENC and the RT/TTU engines. A stock CMP 50HX
masks them in fuse-shadow registers; the `codec-fuse/` second-stage EFI clears
the codec bits and, after that codec guard succeeds, writes
`OPT_SM_TTU_EN=1` (`0x21168`) after the Row-0/1 re-sense performed by NVUU
with `tpc_unlock=all-off`. This stage is not installed automatically by
`install.sh`: install NVUU first, build and deploy `codec-fuse/50HXCODEC.EFI`,
and point `chain_target` in `tx.ini` to it. Instructions, safety gates and
validation: [docs/NVDEC_NVENC_UNLOCK.md](docs/NVDEC_NVENC_UNLOCK.md) and
[docs/RT_UNLOCK.md](docs/RT_UNLOCK.md).

RT performance (Blender Benchmark 4.2.0, OptiX, scenes `monster`, `junkshop`,
`classroom`):

| Configuration | Score | vs RTX 2080 Ti |
|---|---:|---:|
| CMP 50 HX, 170 W default (median of 6 runs, 2 per GPU) | 2655.42 | 94.9% |
| CMP 50 HX, 225 W maximum (median of 3 runs) | 2783.91 | 99.5% |
| RTX 2080 Ti, public Blender Open Data median, 111 results | 2798.31 | 100% |

The 2080 Ti row is an external public reference, not a local measurement;
the BOD median is not power-limit normalized (reference VBIOS: 250 W target,
280 W maximum). The 225 W CMP run was temporary; the cards were restored to
170 W. Repro: [tools/rt-bench/README.md](tools/rt-bench/README.md).

## Detailed documents

- [Combined Linux TPC and PCIe procedure](docs/LINUX-GEN3.md#combined-tpc-and-pcie-validation)
- [Patch history and evidence](docs/CMP50HX.md)
- [SM and fuse research notes](findings.md)
- [Repository EFI unlock](efi-unlock/README.md)
- [20 GB card support](docs/20GB.md)
- [P2P setup](docs/P2P.md)
- [NVDEC/NVENC activation](docs/NVDEC_NVENC_UNLOCK.md)
- [RT/TTU activation and comparison](docs/RT_UNLOCK.md)
- [Patch source](patches/cmp50hx/)
- [Russian README](README.RU.md)
