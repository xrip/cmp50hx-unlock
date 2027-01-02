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

The three reference bridge windows each held 16 GiB plus 32 MiB.
Neither 20 GiB card qualified. The module built for 7.2.9-cmp50hx.
The automatic 32 GiB branch still needs a live test on a larger window.
