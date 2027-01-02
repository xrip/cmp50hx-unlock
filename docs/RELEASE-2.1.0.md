# CMP 50HX v2.1.0 — Linux suite and direct NVMe reads

The Linux suite combines the patched NVIDIA driver, SM tools, PCIe training and experimental GPUDirect Storage (GDS).
One installer prepares these components for the next boot. The hardware and boot configuration determine which features work.

## Choose a download

| File | Use |
|---|---|
| `cmp50hx-suite-linux.run` | Full suite for Ubuntu on x86-64. Start here for Linux. |
| `cmp50hx-gds-linux.tar.gz` | GDS tools and guide for an existing driver installation. |
| `cmp50hx-unlock-linux.run` | EFI installer only. It does not install the Linux driver or GDS. |
| `cmp50hx-unlock-linux.tar.gz` | EFI files and scripts for manual installation. |
| `cmp50hx-unlock-windows.zip` | Windows installer, checker and uninstaller. GDS and SM screening require Linux. |

## Install the Linux suite

1. Enable UEFI boot and Above 4G Decoding. Disable Secure Boot for the unsigned modules.
2. Install the headers for your running kernel. Keep an internet connection available.
3. Stop GPU workloads. Save your EFI configuration. Check that a rescue kernel boots.
4. Download the suite and its matching `.sha256` file. Run these commands in the download directory.

```bash
sha256sum -c cmp50hx-suite-linux.run.sha256
sudo bash cmp50hx-suite-linux.run
```

5. Read the SM, GDS and initramfs results. Resolve boot errors before you reboot.
6. Reboot to load the driver. Check each card after PCIe training finishes.

```bash
nvidia-smi --query-gpu=pci.bus_id,memory.total,pcie.link.gen.current,pcie.link.width.current --format=csv
journalctl -b -u cmp50hx-gen3.service --no-pager
cmp-tune status
```

The installer can change EFI boot order. It can also replace the NVMe driver on the boot drive.
Automatic NVMe installation targets kernel `7.2.9-cmp50hx` with an ext4 root directly on NVMe.
Our server used a one-time boot entry. We did not test the complete persistent installation on a fresh system.

## What changes

- **Compute.** The patched 610.43.03 driver restores the instruction rate on active streaming multiprocessors (SMs).
- **SM selection.** On eligible Ubuntu systems, the installer builds a patched NVUU loader. It preserves an existing `tx.ini`. A new profile requests disabled TPCs in active graphics clusters. Each TPC contains two SMs.
- **Screening.** Separate cold boots let you test disabled clusters. The scanner checks SM IDs, OpenCL throughput and GPU errors. A warm reboot can retain the previous mask. Use a verified recovery method before scanning.
- **PCIe.** The boot service trains each link separately. It attempts Gen3 and can retain Gen2 when Gen3 fails. Two test cards reached Gen3 x16. The third reached Gen2 x1.
- **ReBAR.** For cards above 16 GiB, the installer passes candidate PCI addresses to the driver. The driver checks bridge space and alignment before requesting 32 GiB. All three test cards retained 16 GiB. The automatic 32 GiB branch still needs a hardware test.
- **GPU peers.** The driver enables BAR1 peer mappings. All three GPU pairs reported peer access. We did not measure network RDMA or peer bandwidth.
- **Power.** The idle governor starts at boot. Use `cmp-tune list` to inspect the available clock and power profiles.

The combined SM profile reached 70, 60 and 72 active SMs on three separate cards.
One card produced GPU faults with GPC0 active. We kept that cluster disabled.
These counts describe individual boards. The installer does not apply the test server's masks to other computers.

## Direct storage for cuFile applications

GDS lets an NVMe controller transfer data directly to GPU memory.
Applications can use this path for model weights, datasets and other large files.
The application must use cuFile. Ordinary file reads and memory mappings keep their existing behavior.

The launcher loads a library into the selected process. It registers GPU allocations with NVIDIA's resource manager.
It also changes the GPUDirect capability response for CMP cards inside that process.
The NVMe hook and `nvidia-fs` then map GPU pages for DMA. This path needs no debugger.

Use CUDA 13.3 with cuFile headers. Select an NVMe directory with enough free space.
Stop other GDS jobs before the benchmark. The example uses CUDA device 0 with two workers.

```bash
export CMP50HX_GDS_WORKDIR="$HOME/tmp/cmp50hx-gds"
cmp-gds bench 0 2
```

To start a cuFile application, use `cmp-gds exec PROGRAM [ARGUMENTS...]`.
The benchmark disables CPU fallback. Other programs control their own fallback settings.
Check the read counters in `/proc/driver/nvidia-fs/stats` to confirm direct transfers.

| PCI bus | SMs | Workers | Verified throughput |
|---|---:|---:|---:|
| 03 | 70 | 4 | 931 MB/s |
| 04 | 60 | 4 | 981 MB/s |
| 06 | 72 | 2 | 218 MB/s |

Each run read 128 MiB in 64 KiB requests. The rates include the copy to host memory for verification.
The benchmark checked every word. The driver recorded 128 MiB per card.
NVIDIA's unmodified `gdsio` also completed reads on each card with both allocation modes.
A single 2 MiB registration caused an I/O error on this host. Use separate 64 KiB registrations.

## Windows and recovery

On Windows, extract the ZIP. Run `50HXInstaller.exe` as administrator. Select **Install**.
The Windows package retains the v2.0 EFI and PCIe features. We did not test a Windows boot on these cards.

For EFI recovery, select Ubuntu in firmware. Restore the previous boot order from the saved record.
For GDS recovery, follow the module removal instructions before rebooting. Never unload the active root NVMe driver.

[SM setup and recovery](https://github.com/xrip/cmp50hx-unlock/blob/v2.1.0/docs/SM-TPC-SCREENING.md) · [GDS setup and recovery](https://github.com/xrip/cmp50hx-unlock/blob/v2.1.0/docs/GDS-NVME.md) · [PCIe training](https://github.com/xrip/cmp50hx-unlock/blob/v2.1.0/docs/LINUX-GEN3.md) · [Peer access and ReBAR](https://github.com/xrip/cmp50hx-unlock/blob/v2.1.0/docs/P2P.md)
