# Linux PCIe Gen3 activation for CMP 50HX

This guide documents the complete Linux sequence that brings CMP 50HX cards
(device `10de:1e09`) and their upstream root ports to PCIe Gen3 `8.0 GT/s x16`
with NVIDIA open kernel modules `610.43.03`. It covers the kernel patch, the
Gen3 UEFI payload, BIOS prerequisites, the Linux RM helper, the boot-time
trainer and the systemd unit.

A Russian translation is in [`LINUX-GEN3.RU.md`](LINUX-GEN3.RU.md).

## Validated configuration and result

The sequence was validated on a host with three CMP 50HX cards:

| Item | Tested value |
|---|---|
| Kernel | `6.8.0-136-generic` |
| Driver | NVIDIA open modules `610.43.03`, branch `early-gen3-retrain` |
| Tested artifact | `610.43.03-6.8.0-136-generic-ca0e18d109eb` |
| GPU 0 → upstream | `0000:03:00.0 → 0000:00:03.0` |
| GPU 1 → upstream | `0000:81:00.0 → 0000:80:02.0` |
| GPU 2 → upstream | `0000:82:00.0 → 0000:80:03.0` |
| Final link | `8.0 GT/s PCIe x16` on both ends of all three links |
| Tested EFI payload SHA-256 | `94a8c60097b4f24b143396b07797e2f5ce0f7bbe37d10e9c031c4fe721b2f4eb` |
| Original EFI payload SHA-256 | `4d42434b7762f9c3039dea80653a4a3e0e9be1cc6f96db31497186df5150297d` |

The final state was checked over a clean boot, an ordinary reboot without any
maintenance command, and after a rollback-preparation test followed by a new
Gen3 activation:

- all three GPU links and all three root-port links report `Speed 8GT/s (ok),
  Width x16 (ok)` and `EqualizationComplete+ EqualizationPhase1+`;
- `Target Link Speed` reads `8GT/s` (TLS=3) on both ends;
- the boot service logs three `<BDF>: PASS, link at 8.0 GT/s PCIe` lines and
  `PASS_GEN3_TRAINED`;
- the optional `llama-server.service` is active and `/health` returns HTTP 200;
- the kernel log contains no NVRM Xid and no AER on the three GPU root ports.

PCIe Gen3 at `8 GT/s` still depends on the board, BIOS, slot and riser signal
integrity. Treat this as a hardware-proven route for the configuration above,
not as a promise that every X99/X299 board will train Gen3.

## Why Linux needed an extra sequence

Patch `10-cmp50-early-gen3-retrain.patch` makes the fork driver preserve the
adopted Gen3 capability through GSP boot:

```text
CMP50_GEN3: EARLY_RETRAIN_DONE cap=00453d03 cap_after=00453d03 ...
CMP50_PCIE: ALREADY_ADOPTED at open cap=00453d03 target_gen=3
CMP50_GEN3: ADOPT_PASS mode=normal cap=00453d03 tries=0 gen=3
```

That fixes the `ADOPT_FAIL` / capability-clamp path, but on Linux with
GSP-RM `610.43.03` the driver's own retrain still leaves the link at
`2.5 GT/s` or `5.0 GT/s`. The working route is:

1. boot the Gen3 EFI payload;
2. let the patched driver initialize all GPUs;
3. wait for the idle governor to force `P8`;
4. ask NVIDIA RM for Gen2 (`SET_PCIE_SPEED(2)`), which succeeds;
5. ask NVIDIA RM for Gen3 (`SET_PCIE_SPEED(3)`), which returns
   `0x40 NV_ERR_INVALID_STATE` on this firmware — **but still arms the GPU
   Gen3 target**;
6. run the fork policy/root-port retrain helper with `CMP50_PCIE_GEN=3`;
7. latch `TLS=3` on the GPU and upstream port and verify `8.0 GT/s x16`.

The step that is easy to miss is step 5. Without the rejected RM `SET(3)`
request, the fork userspace retrain remains at Gen2 even though the root ports
advertise Gen3. This was confirmed on a clean boot: omitting `SET(3)` produced
Gen2, while the same boot with `SET(3)` produced Gen3 on all three cards.

## Prerequisites

### 1. BIOS / IIO root-port settings

Each GPU root port must advertise Gen3. On the tested X99/Xeon E5 v4 host the
following BIOS settings were used for the three ports:

| Socket/port | PCI BDF | Link Speed | Gen3 Eq Mode | Gen3 Linkup Flow | Gen3 Retrain Type |
|---|---|---|---|---|---|
| Socket 0 PcieD03F0 - Port 3A | `0000:00:03.0` | Gen3 | Advanced | Gen1->Gen2->Gen3 | Skip |
| Socket 1 PcieD02F0 - Port 2A | `0000:80:02.0` | Gen3 | Advanced | Gen1->Gen2->Gen3 | Skip |
| Socket 1 PcieD03F0 - Port 3A | `0000:80:03.0` | Gen3 | Advanced | Gen1->Gen2->Gen3 | Skip |

Menu path on this firmware: `Advanced → IIO Configuration → IIO0
Configuration` (or `IIO1 Configuration`) → the port entry above. The
`Gen3 Linkup Flow` option may only become visible after `Gen3 Eq Mode` is set to
`Advanced`.

Check that the root ports are Gen3-capable before continuing:

```bash
for gpu in $(lspci -Dnnd 10de:1e09 | awk '{print $1}'); do
  up=$(basename "$(dirname "$(readlink -f /sys/bus/pci/devices/$gpu)")")
  echo "=== $gpu -> $up"
  lspci -s "$up" -vv | grep -E 'LnkCap:|LnkCap2:|LnkSta:|LnkCtl2:'
done
```

Expected root-port capability:

```text
LnkCap: Speed 8GT/s, Width x16
LnkCap2: Supported Link Speeds: 2.5-8GT/s ...
```

If `LnkCap` says `5GT/s` or `LnkCap2` only advertises `2.5-5GT/s`, fix BIOS
before going further; userspace cannot train Gen3 through a Gen2-only root
port.

### 2. Gen3 UEFI payload

Build the EFI payload from the fork tree. The Gen3 code is already in
`efi-unlock/`; it opens the privilege gates and clears the volatile Gen3 fuse
shadows before the OS loads:

```bash
make efi
strings -el efi-unlock/50HXUNLK.EFI | grep -E '\[gen3(fuse|gates)\]'
```

A good payload contains `[gen3fuse]` and `[gen3gates]` and writes the following
to `/boot/efi/50hx_log.txt` after boot:

```text
[50HX] *** UNLOCKED (SS0=0x88888888 SS1=0x8) ***
[gen3gates] DBG_PLM=0xffffffff XP3G_PLM0=0xffffffff (0xffffffff = open)
[gen3fuse] PASS restored=8 en=0x00000001 gen3=00000000/00000000/00000000 ...
```

The EFI does **not** perform the Linux BAR0 policy/retrain itself. Do not run
the old userspace Gen3 service before the NVIDIA driver is loaded: touching GPU
BAR0 while the driver has not initialized the GPU causes AER and leaves
GSP/RM in a state where Gen3 will not train.

Back up the original canonical payload before replacing it, then install the
Gen3 payload with the repository EFI installer:

```bash
sudo cp -a /boot/efi/EFI/50HX/50HXUNLK.EFI /root/50HXUNLK.EFI.gen2-backup
sudo bash efi-unlock/install-linux.sh
```

`install-linux.sh` copies the payload to `\EFI\50HX\50HXUNLK.EFI`, creates the
`50HX Unlock` boot entry, places it first in `BootOrder`, and sets `BootNext`
for the next boot. On the tested host the existing canonical entry pointed at
`\EFI\50HX\50HXUNLK.EFI`, so replacing the file in place kept
`BootOrder` unchanged (`BootCurrent: 0006`, `Boot0006 "50HX Unlock"`).
Secure Boot must be off or the EFI must be signed with a certificate enrolled
in firmware `db`; otherwise firmware will refuse the payload.

### 3. Patched kernel modules

The branch `early-gen3-retrain` includes patch 10 and adds it to `build.sh`.
Build the modules for the running kernel:

```bash
bash build.sh
sudo test -d "artifacts/610.43.03-$(uname -r)" && echo artifact-present
```

Install them with the normal repository installer (`sudo bash install.sh` or
the release `.run`). The installer writes a modprobe line with
`cmp50_pcie_gen3=1`, but the Linux Gen3 route also needs two NVIDIA registry
options so RM accepts speed-change requests:

```conf
# /etc/modprobe.d/cmp50hx-unlock.conf
options nvidia cmp50_rebar_size=8 cmp50_pcie_gen3=1 NVreg_EnablePCIeGen3=1 NVreg_RegistryDwords="RMPcieLinkSpeed=0x5"
```

Keep the `cmp50_rebar_size` value selected by your installer; in the tested
host it is `8` (16 GiB BAR1). Without `NVreg_EnablePCIeGen3=1` and
`RMPcieLinkSpeed=0x5`, RM `SET_PCIE_SPEED(3)` returns `0x56
NV_ERR_NOT_SUPPORTED` instead of `0x40`. Run `sudo depmod -a` and rebuild the
initramfs (`sudo bash install-initramfs.sh`) after changing module files or
modprobe options.

The driver must report `cmp50_pcie_gen3=1` and come from the fork artifact:

```bash
modinfo -F version nvidia
cat /sys/module/nvidia/parameters/cmp50_pcie_gen3
sudo grep -a -m1 -o 'CMP50_GEN3' "/lib/modules/$(uname -r)/updates/nvidia.ko"
```

### 4. Linux userspace tools

The repository provides the files used on the test host:

| File | Installed path | Purpose |
|---|---|---|
| `cmp50hx/cmp50hx-gen2.sh` | `/usr/local/sbin/cmp50hx-gen3` | Fork policy + upstream retrain helper; honors `CMP50_PCIE_GEN=3` |
| `linux-gen3/cmp50hx-rm-pcie.c` | compile to `/usr/local/sbin/cmp50hx-rm-pcie` | Minimal Linux legacy-RM helper for `SET_PCIE_SPEED(1/2/3)` |
| `linux-gen3/cmp50hx-gen3-train` | `/usr/local/sbin/cmp50hx-gen3-train` | Staged Gen3 trainer / orchestrator |
| `linux-gen3/cmp50hx-gen3.service` | `/etc/systemd/system/cmp50hx-gen3.service` | Boot-time systemd unit |
| `idle-governor/` | `cmp-idle-governor.service` | Forces idle P8; the trainer waits for P8 |

Required runtime commands: `bash`, `systemctl`, `journalctl`, `lspci`,
`setpci`, `nvidia-smi`, `curl`, `modprobe`, `timeout`, and `gcc`/`cc` at build
time. The RM helper includes its own ioctl/ABI definitions and does not need
the NVIDIA SDK.

Install the helpers, compile the RM helper and install the unit:

```bash
sudo install -m 0755 cmp50hx/cmp50hx-gen2.sh /usr/local/sbin/cmp50hx-gen3

sudo cc -O2 -Wall -Wextra -Werror -std=c11 \
  linux-gen3/cmp50hx-rm-pcie.c -o /tmp/cmp50hx-rm-pcie
sudo install -m 0755 /tmp/cmp50hx-rm-pcie /usr/local/sbin/cmp50hx-rm-pcie

sudo install -m 0755 linux-gen3/cmp50hx-gen3-train /usr/local/sbin/cmp50hx-gen3-train
sudo install -m 0644 linux-gen3/cmp50hx-gen3.service /etc/systemd/system/cmp50hx-gen3.service

# The Gen2 boot service and Gen3 trainer must not race each other.
sudo systemctl disable --now cmp50hx-gen2.service
sudo systemctl daemon-reload
sudo systemctl enable cmp-idle-governor.service
sudo systemctl enable cmp50hx-gen3.service
```

`cmp-idle-governor.service` is installed by the repository installer but is
not enabled by default. Enable it on hosts where the CMP cards do not enter P8
on their own; the trainer starts it explicitly and waits up to 90 seconds for
every GPU to report `P8`. If the unit is not installed at all, the script logs
a warning and still waits for P8, but reliable bring-up needs the governor.

`llama-server.service` is optional for training. The trainer stops it before
training when present, and after a successful train starts it and waits for
`/health` (default `http://127.0.0.1:8080/health`). If the unit is absent the
trainer exits successfully after the link checks. Override the unit or URL
with `CMP50HX_LLAMA_UNIT` and `CMP50HX_HEALTH_URL`.

Do not use a userspace remove/rescan helper (the test host's obsolete
`cmp50hx-gen3-rescan` is not part of this repository): a remove/rescan destroys
the GSP/RM state that this sequence depends on. The old `cmp50hx-gen2` service
and the Gen3 trainer are mutually exclusive.

## Boot and expected behavior

After installing the EFI, modules, helpers and units, reboot:

```bash
sudo reboot
```

`cmp50hx-gen3.service` (Type=oneshot) runs
`/usr/local/sbin/cmp50hx-gen3-train` at boot. The expected order is:

1. load or wait for the NVIDIA driver and all three CMP 50HX devices;
2. wait for all GPUs to report `P8` from the idle governor;
3. if every link is already Gen3 x16, only latch `TLS=3` and do not downshift;
4. otherwise, for each GPU:
   - `SET_PCIE_SPEED(2)` → `status=0x0`, link `5.0 GT/s x16`;
   - `SET_PCIE_SPEED(3)` → `status=0x40` (expected), link stays Gen2;
   - run `CMP50_PCIE_GEN=3 /usr/local/sbin/cmp50hx-gen3`;
   - set `TLS=3` on GPU and upstream port;
5. log `PASS, link at 8.0 GT/s PCIe` for every GPU and
   `PASS_GEN3_TRAINED`;
6. optionally start `llama-server.service` and wait for HTTP 200.

A successful journal looks like this (timestamps and PID vary):

```text
cmp50hx-gen3-train: driver ready: 3 CMP 50HX: 0000:03:00.0 0000:81:00.0 0000:82:00.0
cmp50hx-gen3-train: all GPUs are in P8
cmp50hx-gen3-train: 0000:03:00.0: RM SET_PCIE_SPEED(2), attempt 1
cmp50hx-gen3-train: 0000:03:00.0: Gen2 link ready (5.0 GT/s PCIe)
cmp50hx-gen3-train: 0000:03:00.0: requesting Gen3 target via RM SET_PCIE_SPEED(3)
cmp50hx-gen3-train: 0000:03:00.0: RM SET_PCIE_SPEED(3) rejected (link Gen2); root-port retrain will finish the transition
cmp50hx-gen3-train: running fork policy/retrain helper with CMP50_PCIE_GEN=3
cmp50hx-gen3-train: 0000:03:00.0: PASS, link at 8.0 GT/s PCIe (upstream Gen3 x16, target TLS=3)
cmp50hx-gen3-train: PASS_GEN3_TRAINED: all 3 CMP 50HX cards at Gen3 x16
cmp50hx-gen3-train: llama-server.service active; http://127.0.0.1:8080/health -> 200
```

Inspect the service:

```bash
systemctl status cmp50hx-gen3.service
journalctl -b -u cmp50hx-gen3.service --no-pager
```

## Verification

### Link state

Read the live speed and width from sysfs (read-only; safe while the driver is
loaded):

```bash
printf '%-16s %-16s %-16s %-8s %-16s %-8s\n' GPU UPSTREAM GPU_LINK WIDTH UPSTREAM_LINK WIDTH
for gpu in $(lspci -Dnnd 10de:1e09 | awk '{print $1}'); do
  up=$(basename "$(dirname "$(readlink -f /sys/bus/pci/devices/$gpu)")")
  gs=$(cat "/sys/bus/pci/devices/$gpu/current_link_speed")
  gw=$(cat "/sys/bus/pci/devices/$gpu/current_link_width")
  us=$(cat "/sys/bus/pci/devices/$up/current_link_speed")
  uw=$(cat "/sys/bus/pci/devices/$up/current_link_width")
  printf '%-16s %-16s %-16s x%-7s %-16s x%-7s\n' "$gpu" "$up" "$gs" "$gw" "$us" "$uw"
done
```

Expected:

```text
0000:03:00.0     0000:00:03.0     8.0 GT/s PCIe    x16      8.0 GT/s PCIe    x16
0000:81:00.0     0000:80:02.0     8.0 GT/s PCIe    x16      8.0 GT/s PCIe    x16
0000:82:00.0     0000:80:03.0     8.0 GT/s PCIe    x16      8.0 GT/s PCIe    x16
```

Check the PCIe capability and equalization state:

```bash
for gpu in $(lspci -Dnnd 10de:1e09 | awk '{print $1}'); do
  echo "=== $gpu"
  lspci -s "$gpu" -vv | grep -E 'LnkCap:|LnkCap2:|LnkSta:|LnkSta2:|LnkCtl2:'
done
```

A trained Gen3 link has `LnkSta: Speed 8GT/s (ok), Width x16 (ok)`,
`LnkCtl2: Target Link Speed: 8GT/s`, and `EqualizationComplete+
EqualizationPhase1+`.

### EFI and driver evidence

```bash
sudo grep -a -E '\[gen3gates\]|\[gen3fuse\]|UNLOCKED|chainload: our path' \
  /boot/efi/50hx_log.txt | tail -10

sudo dmesg | grep -E 'CMP50_GEN3|CMP50_PCIE|CMP50_GEN2' | tail -40

sudo dmesg | grep -i -E 'AER:|NVRM: Xid' | tail -20
```

Expected driver messages include `CMP50_GEN3: FUSE_PASS` (or
`FUSE_ALREADY_CLEAR`), `POLICY_PASS phase=post-booter target_gen=3 CAP=00453d03`,
`EARLY_RETRAIN_DONE`, `ALREADY_ADOPTED` and `ADOPT_PASS ... gen=3`. The
userspace retrain success is logged by `cmp50hx-gen3.service` as
`PASS, link at 8.0 GT/s PCIe`. The test host had no NVRM Xid and no AER on
`00:03.0`, `80:02.0`, `80:03.0`; two/three Correctable AER `BadTLP` entries
were observed on an unrelated root port `0000:00:01.0` and are not a Gen3 link
failure.

### Optional host check

The reference host also uses a management script `cmp50hx-pcie` (not required
for training) with `preflight`, `status`, `verify` and `postboot-check`
commands. Those commands are host-specific. The portable proof is the sysfs /
`lspci` readback and the `cmp50hx-gen3.service` PASS lines shown above.

## Important failure modes and negative results

- **Do not touch GPU BAR0 before NVIDIA has initialized the GPU.** An old
  Gen3 service that wrote policy before driver load caused AER and could not
  train Gen3. The EFI only clears fuse shadows/gates pre-OS; the OS policy is
  written by the driver and the userspace helper after initialization.
- **Do not run remove/rescan.** A remove/rescan helper (such as the test host's
  obsolete `cmp50hx-gen3-rescan`, not included here) or any `echo 1 >
  /sys/bus/pci/devices/.../remove` + rescan breaks GSP/RM state. After that,
  RM `SET_PCIE_SPEED(3)` may return `0x40` or `0x56` and no retrain works.
- **Do not skip RM `SET_PCIE_SPEED(3)`.** It returns `0x40` on GSP-RM
  `610.43.03`, but the failed request is what arms the GPU Gen3 target on this
  firmware. `SET(2)` alone followed by root-port retrain stayed at Gen2 on a
  clean boot.
- **Do not downshift a working Gen3 link and expect live re-training.** The
  userspace root-port retrain is one-shot per driver initialization. After
  Gen3 has been reached, an RM downgrade to Gen2 followed by the same retrain
  does not return Gen3 in that boot. The trainer therefore leaves an already
  Gen3 link alone; if boot-time training fails it falls back to Gen2 and the
  next clean reboot gets a fresh attempt.
- **`RM SET(3)` status `0x56` is a registry/configuration problem.** Check
  `NVreg_EnablePCIeGen3=1` and `NVreg_RegistryDwords="RMPcieLinkSpeed=0x5"`
  in the modprobe options and that the patched module is loaded.
- **`gpuGen=1` in RM link info is normal.** The useful fields are
  `capGen=3`, `max=Gen3` and the actual PCIe `LnkSta` speed/width; `gpuGen` is
  a firmware reporting field on CMP 50HX.
- **CPU-RM without GSP does not work** in the tested open module: the
  experimental `cpu-rm-test` branch fails with
  `RmInitAdapter: osInitNvMapping failed (0x22:0x40:894)`. It is not part of
  this route.
- **BIOS settings alone are not enough.** After the root ports advertise Gen3,
  the driver still needs patch 10, the Gen3 EFI, P8, RM priming and the
  userspace retrain. Conversely, a Gen2-only root port cannot be fixed from
  userspace.

## Rollback

To return to the Gen2 baseline:

1. `sudo systemctl disable --now cmp50hx-gen3.service`.
2. Re-enable the Gen2 service if your install has one:
   `sudo systemctl enable --now cmp50hx-gen2.service`.
3. Restore the original EFI payload from your backup to
   `/boot/efi/EFI/50HX/50HXUNLK.EFI` (and keep the original `BootOrder` entry
   pointing at it). Original payload SHA-256 on the tested host was
   `4d42434b7762f9c3039dea80653a4a3e0e9be1cc6f96db31497186df5150297d`.
4. Set `cmp50_pcie_gen3=0` and remove the Gen3-only registry options from
   `/etc/modprobe.d/cmp50hx-unlock.conf` (keep your `cmp50_rebar_size`).
5. Optionally remove `/usr/local/sbin/cmp50hx-gen3-train` and
   `/usr/local/sbin/cmp50hx-rm-pcie`, run `systemctl daemon-reload`, `depmod -a`
   and rebuild the initramfs.
6. Reboot and verify `5.0 GT/s x16` on all cards and `llama-server` health.

On the reference host, `cmp50hx-rollback-gen2 --no-reboot` restored the
original canonical EFI and Gen2 unit state, and a following
`activate-gen3 --reboot` returned to Gen3. A full rollback including reboot
was not run on production; keep the EFI and modprobe backups from the
installation steps so rollback is possible without relying on a wrapper.

## Files added by this change

- `linux-gen3/cmp50hx-gen3-train` — staged trainer;
- `linux-gen3/cmp50hx-rm-pcie.c` — minimal RM `SET_PCIE_SPEED` helper;
- `linux-gen3/cmp50hx-gen3.service` — systemd unit for the trainer;
- `docs/LINUX-GEN3.md` — this English guide;
- `docs/LINUX-GEN3.RU.md` — Russian guide;
- `patches/cmp50hx/10-cmp50-early-gen3-retrain.patch` and the `build.sh`
  change — kernel patch that preserves Gen3 capability through GSP boot
  (already in `early-gen3-retrain`).

The test host's snapshot/rollback wrapper `cmp50hx-pcie` is intentionally not
included: it is tied to that host's baseline and boot layout. The portable
pieces required to activate Gen3 on Linux are in `linux-gen3/`; use the
commands above for the equivalent EFI and rollback steps.
