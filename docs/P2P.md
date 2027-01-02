# P2P between CMP 50HX cards (and RTX 20 series) — verified recipe

Issue #14 (avb80) proved working peer-to-peer CUDA access between an
RTX 2080 Ti and 3× CMP 50HX on Proxmox 7.0.14, driver 610.43.03 built
from open-gpu-kernel-modules with the cmp50hx-unlock patches plus the
aikitoria P2P patch applied on top.

The local build now applies the same P2P path for 610.43.03. It includes
the TU102 BAR1 sizing patch for an RTX 2080 Ti peer, the aikitoria P2P
patch, and the Turing BAR1 P2P fixes from issue #14. The CMP 50HX BAR1
size stays controlled by cmp50_rebar_size: selector 8 gives 16 GiB and
selector 9 gives 32 GiB when the card supports it. The RTX 2080 Ti
patch sets tu102_bar1_size to 9 by default.

The upstream issue report is hardware-verified. On 2026-10-06, this repo's
build was installed on Ubuntu 24.04.4 with kernel 6.8.0-139-generic and
two 20 GiB CMP 50HX cards. nvidia-smi topo -p2p r and -p2p w reported
OK for both GPU directions.

On 2026-12-30, a three-card CMP 50HX host ran another stock-to-unlock check.
The stock driver and boot path reported GNS for every pair in both matrices.
The combined NVUU TPC and Gen3 path reported OK for every pair. Both runs used
the same overclock: 170 W, +0 MHz core offset and +1000 MHz memory offset.
The host used kernel 7.2.9-cmp50hx and NVIDIA open modules 610.43.03.

This test reports the driver's P2P capability. It does not measure P2P
transfer speed. The OpenCL stock-to-unlock A/B did not run a CUDA transfer
benchmark. On this host, booting with intel_iommu=on iommu=pt made GSP startup
fail. The prior mitigations=off boot line was restored.

Kernel command line used:

```
intel_iommu=on iommu=pt video=efifb:off pci=realloc,hpmemsize=8G,hpmmiosize=256M disable_acs_redir=<bdf-of-each-switch-port>
```

Notes:

- `pci=realloc,hpmemsize=8G` makes Linux grow the prefetchable bridge
  windows at boot — the same effect the pre-OS ReBAR activation needs
  when the firmware-assigned window is too small.
- Each GPU needs ReBAR enabled: the kernel-side patch
  `patches/cmp50hx/03-cmp50-rebar.patch` (selector 8 = 16 GiB; #47 also
  proved selector 9 = 32 GiB on 20/22 GB mods) or the pre-OS activation
  in the unlock EFI (v1.1.13+).
- Verification: `p2pBandwidthLatencyTest` (CUDA samples) must print
  `CAN Access Peer Device` for every pair.

Full thread with lspci/ReBAR output and numbers:
https://github.com/xrip/cmp50hx-unlock/issues/14

## Automatic BAR1 sizing

The installer passes PCI addresses for cards above 16 GiB to
`cmp50_rebar_large` when nvidia-smi can report memory sizes.
With selector 8, the driver keeps an existing 32 GiB BAR1 or requests
32 GiB for a listed card with a dedicated bridge and sufficient aligned
space for BAR1 and BAR3. Otherwise it requests 16 GiB. The card's
advertised sizes and Linux PCI resource allocation still limit the result.
The explicit --rebar-32g option requests selector 9 on every CMP card.

Before EFI placement, the three reference bridge windows each held 16 GiB plus 32 MiB.
Neither 20 GiB card qualified. The module built for 7.2.9-cmp50hx.
The automatic 32 GiB branch still needs a live test on a larger window.

## RC8 placement before Linux

The [RC8 loader](https://github.com/physicsdolphin/nv-uefi-unlocker/tree/bcb392ef768c101e520447cb77a35af025fb11ce)
can allocate bridge space before the Linux driver starts.
On 2027-01-02, the root window spanned 256 GiB. The initial bridge windows held only 16 GiB plus 32 MiB each.
The early VRAM probe failed on all three cards. The later firmware stage decoded 20, 20 and 10 GiB.

The installer now reads VRAM sizes before replacing the NVIDIA libraries.
For a new NVUU profile, it requests 32 GiB for known cards above 16 GiB.
It leaves other cards to the Linux driver. If nvidia-smi cannot report sizes, Linux retains its normal sizing policy.
The installer preserves an existing tx.ini. Use the patched RC8 loader before adding these keys to an older profile.

The reference host used the following map. Replace the addresses with those of your own GPUs.
The 15/9 pair requests and advertises 32 GiB. The 0/0 pair skips EFI resizing.

```ini
rebar = 0000:03:00.0=15/9, 0000:04:00.0=15/9, 0000:06:00.0=0/0
rebar_route = auto
rebar_realloc = auto
acpi_widen = 0/0
```

The loader selected PCI configuration space. It did not reset the secondary bus or widen ACPI windows.
Linux and nvidia-smi confirmed the same sizes after the trial and a second warm boot.

| PCI bus | VRAM | BAR1 before | BAR1 after | Link | Active SMs |
|---|---:|---:|---:|---|---:|
| 03 | 20 GiB | 16 GiB | 32 GiB | Gen3 x16 | 70 |
| 04 | 20 GiB | 16 GiB | 32 GiB | Gen3 x16 | 60 |
| 06 | 10 GiB | 16 GiB | 16 GiB | Gen2 x1 | 72 |

The active BAR1 sizes can exceed the maximum that lspci lists after Linux starts.
Check the current size and the Region 1 allocation. The larger window does not increase VRAM.
On the next boot, a CUDA program enabled peer access for each ordered pair.
It copied 1 MiB with `cudaMemcpyPeer` and compared every byte on the host.
All six directions passed. This check did not measure peer bandwidth.

The same boot used the temporary GDS initramfs. The direct read check
verified 128 MiB per GPU with CPU fallback disabled. Buses 03, 04 and 06
reached 945, 1057 and 229 MB/s respectively, including verification.
The driver recorded 6144 reads and 384 MiB. All ten BAR1 mappings
succeeded and all ten releases completed. No DMA errors occurred.
These single runs do not establish a speed gain from the larger BARs.
The normal boot entry retains RC8 and restores the stock NVMe driver.

### Device identity and ECC

The RC8 automatic identity rule requires 10 GiB and at least 68 active SMs on CMP 50HX.
Only bus 06 matched those values. On 2027-01-02 a separate diagnostic loader
ran the automatic identity stage on that card after the GPC reset.
It detected 72 SMs and 10240 MiB. The GPU register and PCI configuration
space both changed from `0x1e0910de` to `0x1e0710de`.
The loader restored both values before it started Linux.
This check did not include another reset between the change and the readback.

The original PCI ID selects our compute patch and Gen3 trainer.
Linux booted with `10de:1e09` on all three cards.
The loader shares the identity option across targets. Leave it unset for this mixed rig.
We did not test the NVIDIA driver under the alternate ID.

The TU102 feature readout was `0x000000f3` on all cards. Bit 16 was clear.
The memory controller reported ECC off. Both NVML queries for current and
default ECC mode returned `NVML_ERROR_NOT_SUPPORTED` on each card.
RC8 ignores its ECC option on Turing. These results describe the current
driver and loader. They do not establish whether the hardware can correct errors.
