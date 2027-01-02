# CMP 50HX unlock

**FP32 rose from 0.427 to 19.189 TFLOPS (44.9×, +4,394%) on one CMP 50HX with all 72 SMs active.**

**INT8 DP4A rose from 1.690 to 56.126 TIOP/s (33.2×, +3,221%).**

These figures compare separate OpenCL-Benchmark runs on the same 10 GB card. The benchmark versions differed. We could not confirm identical clock settings. We did not isolate the gain from the 16 extra SMs.

**PCIe on the test host.** Two cards reached Gen3 from Gen1 (2.5 → 8.0 GT/s or 2,500 → 8,000 MT/s per lane). The 72-SM card reached Gen2 x1 from Gen1 x1 (2.5 → 5.0 GT/s or 2,500 → 5,000 MT/s).

Telegram community https://t.me/cmp50hx

## What is this?

This repository builds and installs patched NVIDIA 610.43.03 open kernel modules for CMP 50HX cards with TU102 GPUs. It also contains EFI unlock tools and Linux PCIe trainers.

## What do I get?

- Performance unlock: full-speed FP32 and DP4A on active SMs.
- **SM and TPC.** The base profile exposed 58 to 60 SMs. Separate screening reached 70, 60 and 72 SMs. Results depend on the card.
- PCIe unlock: the Linux trainer selects the highest generation that the GPU and upstream port support. The Windows BYOVD path targets Gen3 and falls back to Gen2 when Gen3 does not train.
- **ReBAR.** The driver checks bridge space before it requests 32 GiB on eligible cards. The test host retained 16 GiB per card.
- 20 GB boards: the driver supports dynamic WPR ranges and passed tests with four 20 GB cards.
- P2P: `nvidia-smi` reports `OK` for every peer pair on the test host. We did not measure peer transfer speed.
- RT/TTU: the optional pre-OS second stage enables the hardware RT engines
  (`OPT_SM_TTU_EN`, `0x21168`) after an NVUU all-gates boot. Vulkan ray-query
  passes on all three cards. The 2027 server test reached a Blender OptiX median
  of 2,942.97, or 105.2% of the external public RTX 2080 Ti median. See the
  [RT guide](docs/RT_UNLOCK.md).
- NVDEC/NVENC: the same optional pre-OS second stage activates the single
  NVDEC0 and NVENC0 on TU102 after NVUU. See the
  [NVDEC/NVENC guide](docs/NVDEC_NVENC_UNLOCK.md).

- **GPUDirect Storage.** The Linux launcher enables direct NVMe reads for compatible cuFile programs. Three cards verified 128 MiB each with CPU fallback disabled.

### Other items

- The CUDA profiler gate patch builds, but it has no live test with a stock profiler.
- The display-output probe is optional and experimental.
- The idle governor and `cmp-tune` profiles manage power and clocks. They do not unlock hardware.

## Stock and full unlock on the same card

We enabled all six TPCs in GPC5 on card `0000:06:00.0`. A CUDA kernel ran on all 72 SMs. The driver logged no Xid errors.

| CMP 50HX · 10 GB | SM | FP32 TFLOPS | INT8 DP4A TIOP/s |
|---|---:|---:|---:|
| Stock driver | 56 | 0.427 | 1.690 |
| Base unlock | 60 | 14.465 | 46.013 |
| Full unlock | **72** | **19.189** | **56.126** |

The stock run used the standard driver and boot path. Both the stock and base runs used OpenCL-Benchmark `088a453` with the same overclock. We set 170 W, a +0 MHz core offset and a +1000 MHz memory offset. The separate 72-SM run used OpenCL-Benchmark v2.1.

Individual screening yielded 70, 60 and 72 SMs across three cards. Enabling GPC0 caused faults on the 60-SM card. See the [stock comparison](docs/LINUX-GEN3.md#full-stock-to-full-unlock-opencl-test) and [per-card results](docs/SM-TPC-SCREENING.md).

## Quick install

### Linux suite

[What changed in v2.1.0](docs/RELEASE-2.1.0.md) · [All downloads](https://github.com/xrip/cmp50hx-unlock/releases/tag/v2.1.0)

Use Ubuntu x86-64 with UEFI and Above 4G Decoding. Disable Secure Boot. Save your EFI configuration. Install matching kernel headers. Keep an internet connection available.

Download [cmp50hx-suite-linux.run](https://github.com/xrip/cmp50hx-unlock/releases/download/v2.1.0/cmp50hx-suite-linux.run) and its [checksum](https://github.com/xrip/cmp50hx-unlock/releases/download/v2.1.0/cmp50hx-suite-linux.run.sha256). Run both commands.

```bash
sha256sum -c cmp50hx-suite-linux.run.sha256
sudo bash cmp50hx-suite-linux.run
```

The suite installs the driver, idle governor, Gen3 trainer, SM tools and GDS tools.
It can add a new EFI entry and replace the NVMe boot driver. Keep a rescue kernel.
Check the summary before rebooting. Existing NVUU profiles stay in place.
[SM screening](docs/SM-TPC-SCREENING.md) needs separate cold boots for disabled GPCs.
Use `cmp-gds exec PROGRAM [ARGS...]` for [cuFile applications](docs/GDS-NVME.md).
Automatic ReBAR sizing checks each GPU and bridge before requesting 32 GiB.

### Windows standard install

Use the [latest Windows release](../../releases/latest). It includes the integrated pre-OS EFI and the Windows Gen3 retrain path with Gen2 fallback. The Windows CMP 50HX boot path still needs a live hardware test.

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

The Windows release puts these guarded codec and RT/TTU writes in the main
`50HXUNLK.EFI`; it does not use the NVUU `tx.ini` chain. The Windows BYOVD
retrain requests Gen3 at logon and falls back to Gen2. The EFI keeps the
existing one-card-per-launch scan. We tested the integrated EFI on the Linux
test host and chainloaded Ubuntu. A Windows CMP 50HX boot was not available
for a live test.

RT performance uses Blender Benchmark 4.2.0, OptiX, and scenes `monster`,
`junkshop`, and `classroom`. The 2027-01-01 server run used 170 W, a +200 MHz
core offset, and a +1000 MHz memory offset. It ran once on each GPU through the
Linux NVUU all-gates chain. These scores do not come from a Windows Boot Manager
run.

| Configuration | GPU BDF | SMs | PCIe | Score | vs RTX 2080 Ti median |
|---|---|---:|---|---:|---:|
| 2027 server run | `0000:03:00.0` | 58 | Gen3 x16 | 2926.77 | 104.6% |
| 2027 server run | `0000:04:00.0` | 60 | Gen3 x16 | 2947.13 | 105.3% |
| 2027 server run | `0000:06:00.0` | 60 | Gen2 x1 | 2942.97 | 105.2% |
| 2027 server median | — | — | — | 2942.97 | 105.2% |
| Earlier reference host, 170 W default clocks (median of 6 runs) | — | — | — | 2655.42 | 94.9% |
| Earlier reference host, 225 W (median of 3 runs) | — | — | — | 2783.91 | 99.5% |
| RTX 2080 Ti, public Blender Open Data median, 111 results | — | — | — | 2798.31 | 100% |

The earlier reference-host rows used different cards and clock settings. They
are not a controlled comparison with the 2027 server run. The RTX 2080 Ti row
is a public reference, not a local measurement. It is not power-normalized.
Reproduction steps are in [tools/rt-bench/README.md](tools/rt-bench/README.md).

## Detailed documents

- [Combined Linux TPC and PCIe procedure](docs/LINUX-GEN3.md#combined-tpc-and-pcie-validation)
- [Patch history and evidence](docs/CMP50HX.md)
- [SM and fuse research notes](findings.md)
- [Per-card TPC screening and activation](docs/SM-TPC-SCREENING.md)
- [Repository EFI unlock](efi-unlock/README.md)
- [20 GB card support](docs/20GB.md)
- [P2P setup](docs/P2P.md)
- [Optional Linux GPUDirect Storage (experimental)](docs/GDS-NVME.md)
- [NVDEC/NVENC activation](docs/NVDEC_NVENC_UNLOCK.md)
- [RT/TTU activation and comparison](docs/RT_UNLOCK.md)
- [Patch source](patches/cmp50hx/)
- [Russian README](README.RU.md)
