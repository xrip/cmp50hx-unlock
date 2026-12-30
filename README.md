# CMP 50HX unlock

This project installs the NVIDIA 610.43.03 open kernel module and EFI unlock tools for CMP 50HX cards with TU102 GPUs.

## What is this?

It combines a Linux driver patch set with EFI tools. The patches add compute, PCIe, ReBAR, and P2P support for tested CMP 50HX cards.

## What do I get?

- Full-speed FP32 and DP4A compute through the EFI and driver paths.
- The NVUU RC6 all-off EFI path exposes 58, 60, and 60 SMs on the three tested cards.
- The Linux trainer reaches Gen3 x16 on cards with Gen3-capable upstream ports. A Gen2-only port stays at Gen2.
- The driver provides a 16 GiB ReBAR option and reports 56 RT cores through supported API paths. The RT count does not prove RT execution.
- P2P capability reports `OK` for tested card pairs. We did not run a transfer benchmark.

## Measured gain

The table shows the locked 56-SM baseline and the combined TPC plus PCIe result. The test used NVIDIA 610.43.03, kernel 7.2.9-cmp50hx, a 170 W limit, and FP32 SGEMM at N=8192.

| GPU BDF | SMs | PCIe link | Locked baseline | Combined median | Change |
|---|---:|---|---:|---:|---:|
| `0000:03:00.0` | 58 | Gen3 x16 | 12.285 TFLOPS | 12.757 TFLOPS | +3.84% |
| `0000:04:00.0` | 60 | Gen3 x16 | 12.004 TFLOPS | 12.667 TFLOPS | +5.52% |
| `0000:06:00.0` | 60 | Gen2 x1 | 12.854 TFLOPS | 13.535 TFLOPS | +5.30% |
| Mean | — | — | 12.381 TFLOPS | 12.986 TFLOPS | +4.89% |

`0000:06:00.0` stays at Gen2 x1 because its upstream port supports only Gen2 x1. The Linux Gen3 guide has the per-card results and test details.

## Quick install

### Linux

Clone the repository and run the source installer:

```bash
git clone https://github.com/xrip/cmp50hx-unlock.git
cd cmp50hx-unlock
sudo bash install.sh --idle-governor
```

The installer adds the guarded TPC handoff option and the Gen3 RM options. It does not install the external NVUU EFI loader or the Gen3 boot trainer.

1. Install the NVUU RC6 EFI loader separately. Set `tpc_unlock=all-off` and `quadro=false`. Configure it to chainload Linux.
2. Follow the [Linux Gen3 guide](docs/LINUX-GEN3.md) to replace the Gen2 service with the Gen3 trainer.
3. Put the NVUU EFI entry first in `BootOrder`. Keep `50HX Unlock` second as a fallback.
4. Reboot the host. Do not unload and reload the NVIDIA modules after the EFI writes.

The combined TPC and Gen3 path has a cold-boot test on three cards. The full procedure and checks are in the [Linux Gen3 guide](docs/LINUX-GEN3.md#combined-tpc-and-pcie-validation).

Published `.run` files need a new release to include these installer changes. Use the source installer from `master` for the combined path.

### Windows

Use the [latest Windows release](../../releases/latest) for the standard EFI compute unlock. Tests cover the combined NVUU TPC and Gen3 path on Linux.

## Details

- [Combined Linux TPC and PCIe guide](docs/LINUX-GEN3.md#combined-tpc-and-pcie-validation)
- [Patch history and evidence](docs/CMP50HX.md)
- [Repository EFI unlock](efi-unlock/README.md)
- [20 GB card support](docs/20GB.md)
- [P2P setup](docs/P2P.md)
- [Patch source](patches/cmp50hx/)
- [Russian README](README.RU.md)
