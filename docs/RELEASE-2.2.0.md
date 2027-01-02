# CMP 50HX v2.2.0 — RC8, 32 GiB BAR1 and physical SM checks

Two 20 GiB cards now use 32 GiB BAR1 each on our test host. The 10 GiB card retains 16 GiB.
Individual screening recovered two more SMs on the first card. CUDA verified arithmetic on all **204 active SMs** after a cold start.

| PCI bus | VRAM | BAR1 | Active SMs | PCIe |
|---|---:|---:|---:|---|
| 03 | 20 GiB | 32 GiB | 72 | Gen3 x16 |
| 04 | 20 GiB | 32 GiB | 60 | Gen3 x16 |
| 06 | 10 GiB | 16 GiB | 72 | Gen2 x1 |

## What changed in Linux

- **ReBAR before Linux starts.** RC8 can move PCI resources to make room for a larger GPU memory window. The installer reads VRAM sizes before it replaces the NVIDIA libraries. A new EFI profile requests 32 GiB for identified CMP cards above 16 GiB. The driver handles other cards. The actual size depends on firmware and PCI address space. BAR1 does not add VRAM.
- **SM screening.** The scanner compares the requested TPC mask with the EFI log after reset. It also checks unique CUDA SM IDs, OpenCL results and NVIDIA Xid errors. Each TPC contains two SMs. The scanner rejects a different physical layout even if the SM count matches.
- **Recovery.** RC8 can skip an isolated TPC edit after a verified rollback. It stops the transaction if it cannot verify recovery.
- **Mixed GPU systems.** The PCIe trainer now checks P8 readiness by CMP bus address. Other GPU models no longer affect that check. See [PR 84](https://github.com/xrip/cmp50hx-unlock/pull/84).

## Install or upgrade

1. Use Ubuntu x86-64 with UEFI, Above 4G Decoding and matching kernel headers. Disable Secure Boot for unsigned modules.
2. Stop GPU workloads. Save the EFI partition and boot order. Check that a rescue kernel boots.
3. Download the Linux suite and its checksum. Run the following commands with internet access.

```bash
sha256sum -c cmp50hx-suite-linux.run.sha256
sudo bash cmp50hx-suite-linux.run
```

4. Check the installer summary before rebooting. The suite can change EFI boot order and the NVMe boot driver.
5. After reboot, check BAR1 with `nvidia-smi -q`. Check PCIe training with `journalctl -b -u cmp50hx-gen3.service`.

**Existing NVUU users:** The installer preserves an existing tx.ini and skips EFI deployment in that case.
To use the new EFI features, build the patched RC8 loader and review your per-card map before switching boot entries.
Keep your previous entry available. See the [loader guide](https://github.com/xrip/cmp50hx-unlock/blob/v2.2.0/docs/SM-TPC-SCREENING.md) and [ReBAR example](https://github.com/xrip/cmp50hx-unlock/blob/v2.2.0/docs/P2P.md#rc8-placement-before-linux).

## What the tests establish

The base profile requests disabled TPCs in active clusters. Reaching 72 SMs required separate board tests.
On bus 03, the extra pair passed ten arithmetic checks and reached 18.850 FP32 TFLOPS in OpenCL-Benchmark.
On bus 04, all six single-TPC trials in GPC0 failed. Keep that cluster closed on the reference card.
The release does not enable identity changes or ECC.

All six GPU peer directions passed a 1 MiB copy and byte comparison.
With the earlier 202-SM profile and larger BARs, [GDS](https://github.com/xrip/cmp50hx-unlock/blob/v2.2.0/docs/GDS-NVME.md) verified 128 MiB per card with CPU fallback disabled.
We used a temporary NVMe boot entry. The full persistent installation still needs a fresh-system test.

## Other downloads

- `cmp50hx-unlock-linux.run` and `cmp50hx-unlock-linux.tar.gz` contain the separate EFI installer and its payload.
- `cmp50hx-gds-linux.tar.gz` contains the standalone tools for cuFile applications.
- `cmp50hx-unlock-windows.zip` retains the Windows tools. Extract the ZIP and run `50HXInstaller.exe` as administrator. The RC8 suite changes apply to Linux.
