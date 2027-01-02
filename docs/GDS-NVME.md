# GPUDirect Storage on CMP 50HX

## Suite v2.1.0 — experimental Linux component

The suite runs build-fs when it finds NVMe and cuFile headers.
On kernel 7.2.9-cmp50hx with a direct NVMe ext4 root it also attempts
persistent installation. Check the summary. Skip manual installation if
the suite staged both modules. The automatic path needs a rescue kernel.
The source installer adds `cmp-gds`. For the separate release archive,
extract it and run `bash tools/gds-nvme/run.sh` in place of `cmp-gds`.
The EFI installer does not enable GDS. Use x86-64 Linux, driver 610.43.03,
CUDA 13.3 with cuFile headers, GCC with OpenMP, Git, curl, Python 3,
kmod, make, matching kernel headers and sudo. Use a writable directory
on the NVMe drive for CMP50HX_GDS_WORKDIR. It defaults to $HOME/tmp/cmp50hx-gds.
Each command creates a directory with its logs and build files.

```sh
cmp-gds probe
cmp-gds dry-run
cmp-gds build-fs
```

Save the absolute module path from build-fs. For the one-time trial on
the reference host use the instructions below. For a persistent installation
on a directly mounted NVMe root, first check that a rescue kernel boots.
The following optional command replaces nvme.ko, rebuilds initramfs and
can change the ext4 boot options. It uses the upstream backup and recovery
scripts. We tested the one-time boot method only. Do not mix the methods.

```sh
cmp-gds install
sudo reboot
```

After reboot use the saved path to load the module. Skip this step if it
already runs with read statistics enabled. Run one benchmark at a time.

```sh
sudo insmod /absolute/path/to/nvidia-fs.ko rw_stats_enabled=1
cmp-gds bench 1 4
```

The arguments select the CUDA index and worker count. The command creates
a fresh 128 MiB file and checks the counters. Stop other GDS jobs first.
For suite recovery remove /etc/modules-load.d/cmp50hx-gds.conf,
 /etc/modprobe.d/cmp50hx-gds.conf and the suite copy of nvidia-fs.ko in
the kernel updates directory. Run depmod -a. If the upstream installer
replaced nvme.ko, run `cmp-gds uninstall`. Reboot.
Rebuild for each kernel update. The suite disables the automatic update hook.

## Verified trial

On 2027-01-02 all three cards read the same 128 MiB NVMe file through cuFile.
The probe disabled compatibility mode through the API and read back zero.
It compared every word after each synchronous 64 KiB read.
Times include only cuFileRead calls. They exclude the CPU verification copy.
These are single runs with queue depth one.

| PCI bus | CUDA index | GB/s | nvidia-fs cumulative read MiB |
|---|---:|---:|---:|
| 03 | 1 | 0.683 | 4 to 132 |
| 04 | 2 | 0.672 | 132 to 260 |
| 06 | 0 | 0.259 | 260 to 388 |

The first 2 MiB registration produced one physical segment and 32 DMA
segments. The read failed with EIO and added 16 DMA map errors and one
I/O state error. The 64 KiB runs added no errors. Keep the driver's segment
check. Register each 64 KiB region separately inside the 2 MiB VMM allocation.

## Parallel reads

The current probe measures elapsed time for reads, GPU-to-host copies and
word comparisons. The earlier table measures only the original read calls.
Compare worker counts within this table. Each value is the median of three
128 MiB runs. Each worker owns one registered 64 KiB region.

| Bus | One worker | Selected workers | Verified MB/s | Gain |
|---|---:|---:|---:|---:|
| 03 | 404 MB/s | 4 | 869 | +115% |
| 04 | 407 MB/s | 4 | 814 | +100% |
| 06 | 142 MB/s | 2 | 254 | +79% |

We tried 1, 2, 4, 8 and 16 workers. Bus 04 reached 865 MB/s once
with eight workers but its median was 751 MB/s. The 29 runs added
3712 MiB to the driver counters with no additional DMA or I/O state errors.
The example below sets the worker count for the recorded CUDA order.
Use OMP_NUM_THREADS=1 for the baseline.

## Scope

This experiment uses Ubuntu 24.04, 7.2.9-cmp50hx, NVIDIA open 610.43.03,
CUDA 13.3 and Samsung 970 EVO Plus. The [NVMe patch](https://github.com/studebaker8/gds-nvme-patch/tree/4948b81e6222399b9fd13a84933a37db375dc551)
provides the iterator hooks. The probe registers the VMM allocation with
NV503C using its owning RM device, following the
[GeForce RDMA approach](https://github.com/mcornea/geforce-gpudirect-rdma).
Without registration the persistent page call returned EINVAL.
The library sets the CUDA attribute 116 result for CMP 50HX when a client
resolves the query through dlsym. The installed CUDA driver stays unchanged.
The library registers aligned cuMemAlloc and cudaMalloc allocations and
whole CUDA VMM mappings. It requires an identifiable RM allocation on the
calling thread. Async pools, partial mappings and other driver versions
have no validation. Use a dedicated process with trusted applications.

## Run an existing application

Run as the GPU user. Use the application's normal arguments.

~~~sh
cmp-gds exec /usr/local/cuda/gds/tools/gdsio -f /path/to/existing/file -d 1 -w 1 -s 128M -i 64K -x 0 -I 0 -m 0
~~~

Use an existing 128 MiB or larger file on NVMe. Check the readMiB delta
in /proc/driver/nvidia-fs/stats. Both -m 0 and -m 1 added 128 MiB per run
on each of the three reference GPUs. The benchmark disables compatibility
mode explicitly. Other applications control their own fallback settings.
A process that does ordinary file I/O still needs a cuFile integration.
The launcher also supports applications that need GPUDirect memory
registration without local NVMe. Network RDMA requires an RDMA device
and a working peer-memory driver. The reference host has no RDMA NIC.

On the reference host, the launcher's strict read check verified 128 MiB
on each GPU. Bus 03 reached 931 MB/s with four workers, bus 04 reached
981 MB/s with four, and bus 06 reached 218 MB/s with two. These are
single runs including verification. All six unmodified gdsio runs used
one worker and 64 KiB requests. Their rates ranged from 0.239 to 0.685 GiB/s.

## Repeat the boot trial on this server

The working directory is /home/xrip/tmp/gds-trial.yhYVGB.
It contains the patched nvme.ko, trial.cpio, custom.before and custom.test.
Use the saved files only with the same kernel, root UUID and GRUB configuration.
The archive contains only the replacement module at the stock initramfs path.
GRUB appends it after the original initramfs. The extra entry adds
rootflags=data=ordered and panic=30. Check the recovery console before changing
a root drive driver. A hang can require a manual reset.

```sh
set -e
cd /home/xrip/tmp/gds-trial.yhYVGB
test "$(uname -r)" = 7.2.9-cmp50hx
cmp custom.before /boot/grub/custom.cfg
grub-script-check custom.test
sudo install -m644 trial.cpio /boot/cmp-gds-trial.cpio
sudo install -m644 custom.test /boot/grub/custom.cfg
sudo grub-reboot cmp-gds-trial
sudo reboot
```

After the warm reboot restore the menu and load the temporary module once.

```sh
set -e
cd /home/xrip/tmp/gds-trial.yhYVGB
cmp custom.test /boot/grub/custom.cfg
sudo install -m644 custom.before /boot/grub/custom.cfg
grep -w nvme_v2_register_nvfs_dma_ops /proc/kallsyms
sudo insmod ../gds-nvidia-fs-v2.31.5/src/nvidia-fs.ko rw_stats_enabled=1
```

For a new build use [nvidia-fs v2.31.5](https://github.com/NVIDIA/gds-nvidia-fs/tree/v2.31.5).
Copy kernel-open/nvidia/nv-p2p.h from driver 610.43.03 to ../nvsrc/
relative to its src directory. Run these commands in src.

```sh
./configure "$(uname -r)"
modprobe --show-exports "$(modinfo -n nvidia)" | awk '$2 ~ /^nvidia_p2p_/ {printf "0x%s\t%s\tnvidia\tEXPORT_SYMBOL\t\n",substr($1,3),$2}' > nv.symvers
make -o nv_symbols -o nv_configure NVIDIA_SRC_DIR="$PWD/../nvsrc" KBUILD_MODPOST_WARN= module
modprobe --show-modversions ./nvidia-fs.ko | grep nvidia_p2p
```

## Repeat the measurement

Run cmp-gds bench 1 4, cmp-gds bench 2 4 and cmp-gds bench 0 2
one at a time on this host. Each command checks the pattern and counters.
The next normal warm reboot after the one-time trial restores stock NVMe.
Never unload the root NVMe driver.
