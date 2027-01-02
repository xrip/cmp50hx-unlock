# Per-card TPC screening

One TPC contains two SM. NVUU can select TPCs, but it cannot select one SM inside a TPC. The plan contains 64 masks for one disabled GPC. The scanner stops at the first passing nonzero mask.

## RC8 verification on 2027-01-02

The scanner checks the target GPC in the post-FLR loader log for each nonzero mask.
It also checks the unique SM IDs in Linux. A skipped edit cannot pass on SM count alone.
Keep /boot/efi/loader.log readable by the SSH user.
RC8 can skip an isolated TPC failure after a verified rollback.
It still stops if it cannot verify the restored hardware state.

We retained the working RC7 masks through two RC8 boots with [ReBAR placement](P2P.md).
The CUDA census observed 70, 60 and 72 SMs. We did not repeat the FP32 benchmark.
The 60-SM board still uses a closed GPC0. A warm reboot cannot isolate further masks.

## RC8 follow-up on the same three cards

The base profile left GPC1.TPC1 disabled on bus 03. An explicit
`GPC1.TPC1` request in `tpc_unlock` cleared the remaining bit after reset.
The same TPC was already active on the other two cards. Do not use this
shared setting without checking each card's map.

On bus 03, three CUDA passes each reached 72 distinct SMs.
OpenCL-Benchmark v2.1 measured 18.850 FP32 TFLOPS and 54.862 DP4A TIOP/s.
Ten additional integer checks each reached all 72 SMs without a mismatch.
The same profile passed the arithmetic check after a cold start.

| PCI bus | Active SMs | BAR1 | PCIe |
|---|---:|---:|---|
| 03 | 72 | 32 GiB | Gen3 x16 |
| 04 | 60 | 32 GiB | Gen3 x16 |
| 06 | 72 | 16 GiB | Gen2 x1 |

On bus 04, each of the six individual GPC0 trials failed after a cold start.
The RC8 tests for TPC2 through TPC5 returned CUDA error 715 and Xids 109 and 13.
The four post-reset disable masks were 0x3b, 0x37, 0x2f and 0x1f.
The driver reported TPC0 in each case. Those labels alone cannot identify
which physical component failed. Keep GPC0 closed in the working profile.

### GPC0 controls

Bus 04 still failed with only GPC0.TPC5 active and the tuning services off.
With GPC0.TPC0 active and GPC2.TPC0 closed, the loader reported 60 SMs.
The driver logged repeated Xid 109 errors before the CUDA check.
Thus the failure can occur without exceeding 60 SMs.

On bus 03 we restricted the factory-active GPC0 to one TPC at a time.
Both warm boots started with the same pre-edit TPC masks as the cold baseline.
The TPC0 and TPC5 trials each reached 62 SMs with zero arithmetic errors.
In the TPC5 trials, both cards reported STATUS_TPC[0] = 0x1f and PES_STATUS[0] = 0x3.
PES_OPT and PES_CP both read zero on bus 03 and 0x3 on bus 04.
The controls do not distinguish a fault in the shared hardware from a problem reactivating a disabled GPC.
Check the pre-edit masks on every reboot. These results do not establish warm recovery after a GPU fault.

### Matched PES experiment after v2.2.0

RC8 normally keeps the disable bits of empty PES groups when it reactivates a GPC.
On bus 04, a one-time loader cleared all three GPC0 PES bits in both OPT and CP.
Only TPC5 was active in GPC0. The hardware restored the two empty groups' disable bits in CTRL and STATUS after reset.

| Bus and trial | GPC0 TPC disable mask | PES OPT / CP | PES CTRL / STATUS | CUDA result |
|---|---:|---:|---:|---|
| 03, factory-active GPC0 | 0x1f | 0 / 0 | 3 / 3 | 62 SMs, correct arithmetic |
| 04, normal RC8 | 0x1f | 3 / 3 | 3 / 3 | Census error 715 |
| 04, experimental loader | 0x1f | 0 / 0 | 3 / 3 | Illegal instruction, census error 715 |

The complete post-reset topology records matched on bus 03 and the experimental bus 04 run.
Bus 04 still logged Xids 109 and 13. The subsequent census also triggered an MMU fault (Xid 31).
Clearing OPT and CP alone did not restore execution. This result does not isolate a physical fault.
The release retains the original PES policy.

## Earlier RC7 results

These results came from server `192.168.1.224` with kernel `7.2.9-cmp50hx`, NVIDIA driver `610.43.03`, and NVUU RC7 based on commit `3aac8693a48d840b77b9b34a75f1a8cbae3bb8bf`.

| BDF | Disabled GPC | Tested mask | Readback | OpenCL-Benchmark v2.1 FP32 |
|---|---:|---:|---:|---|
| `0000:03:00.0` | 4 | `0x3f` | 70/72 SM | 18.466 TFLOPS |
| `0000:04:00.0` | 0 remains closed | `all-off` on active GPCs | 60/72 SM | 15.740 TFLOPS |
| `0000:06:00.0` | 5 | `0x3f` | 72/72 SM | 19.189 TFLOPS |

The RC7 profile left `GPC1.TPC1` disabled. The GPC4 row passed at 70 SM.

BDF04/GPC0 failed two single-TPC tests after separate cold cycles. TPC0 read back as active at 62 SM, then caused Xid 109. TPC1 read back as active at 62 SM, then caused Xid 13 MMU NACKs across multiple GPCs and Xid 109. Six earlier single-TPC tests also failed. The logs do not isolate one defective SM.

The loader logs show that it parsed GPC0 and the requested TPC bit. Post-FLR readback shows only the requested TPC active. The failure happens after readback. It does not look like a zero-index parse failure.

The cold boot with `all-off` on BDF04 raised its active rows from 56 to 60 SM. The final collector pass observed every reported SM ID on all three cards. OpenCL-Benchmark v2.1 passed on all three, and the boot had no Xids. The active `tx.ini` matches the tool-generated profile with SHA256 `4beac112701b5bd699acca275c2ac0515d11eb3a21163366ff2559ee3080ac2f`.

OpenCL-Benchmark device ID 0 mapped to BDF06. Device ID 1 mapped to BDF03. Device ID 2 mapped to BDF04. The collector used `clinfo` PCI bus information to find each ID.

The disabled GPC fuse bit alone does not predict whether a row will work. BDF03/GPC4 and BDF06/GPC5 both have that bit set and passed. BDF04/GPC0 has it set and failed.

The raw logs from this run are under `/home/xrip/tmp/cmp50hx-gpc4-first-half-20270101/` on the test server.

## Build OpenCL-Benchmark

Use OpenCL-Benchmark v2.1 from the [release page](https://github.com/ProjectPhysX/OpenCL-Benchmark/releases/tag/v2.1). This release fixes the maximum buffer allocation for NVIDIA driver 610 and newer. Pin the source commit `bf14fde1d84401a6a3114171be888f5ab4993149`.

```sh
git clone --depth 1 --branch v2.1 \
  https://github.com/ProjectPhysX/OpenCL-Benchmark.git \
  /home/xrip/tmp/sm-tpc-lab/OpenCL-Benchmark-v2.1
cd /home/xrip/tmp/sm-tpc-lab/OpenCL-Benchmark-v2.1
chmod +x make.sh
./make.sh 0 1 2
```

The release script builds and runs the benchmark. It accepts OpenCL device IDs. The collector uses `clinfo` PCI bus info to map each BDF to an OpenCL device ID. The SM-ID census uses the CUDA Driver API and reports IDs that ran a test kernel.

## Suite setup and screening

Run `sudo bash cmp50hx-suite-linux.run` on Ubuntu. The suite installs
`cmp-sm` and `cmp-opencl`. On fresh Ubuntu UEFI systems with Secure Boot
off it builds the patched NVUU loader and adds a boot entry for the Ubuntu
shim. The five-second countdown lets you cancel. The loader requests
`all-off` on active GPCs. Existing tx.ini profiles take priority.
Check the setup log for skipped steps. The automatic EFI setup is experimental.
Select Ubuntu in firmware to bypass the loader. Restore the saved BootOrder
with efibootmgr -o using boot.before in the SM backup directory.

For a new disabled GPC, read its physical index from the NVUU log.
An SM count cannot identify that index. Run the controller from another
machine with Python 3.10+, SSH and SCP. The target needs a working NVUU
tx.ini, read access to it, and passwordless sudo for staging and reboot.
Use a verified WoL setup with physical recovery available. The following
example powers off the target repeatedly. Do not run it on our reference host.

```sh
python3 tools/sm-tpc-lab/scan_max.py --host HOST --user USER --ssh-key KEY \
  --bdf 03:00.0 --gpc 4 --opencl-benchmark /usr/local/bin/cmp-opencl \
  --reboot-mode cold --wol-mac MAC --wol-broadcast BROADCAST
```

Replace the example card and GPC. The scan tests the largest masks first.
Pass other cards' results with `--existing-results` to retain them.
Only combine cards with different disabled GPCs or identical masks for
the same GPC. The loader shares one mask across the selected cards.
A timeout can leave the last candidate on the ESP. Restore tx.ini.template
to /boot/efi/tx.ini from a rescue boot before another cold start.
To reapply saved results without a scan use the profile command below.

## Create and test a scan plan

Start from an all-off `tx.ini` template. Get the baseline SM count from a read-only topology report for the target BDF.

```sh
python3 tools/sm-tpc-lab/sm_tpc_lab.py plan \
  --bdf 0000:04:00.0 --gpc 0 --baseline-sms 60 \
  --template /home/xrip/tmp/cmp50hx-gpc4-first-half-20270101/tx.ini.before \
  --out-dir /home/xrip/tmp/sm-tpc-lab/bdf04-gpc0
```

The plan lists all 64 masks. It sorts masks by TPC count, largest first. Each added TPC has an expected increase of two SM.

Write one candidate config:

```sh
python3 tools/sm-tpc-lab/sm_tpc_lab.py candidate \
  --plan /home/xrip/tmp/sm-tpc-lab/bdf04-gpc0/plan.json \
  --mask 0x3f \
  --out /home/xrip/tmp/sm-tpc-lab/bdf04-gpc0/candidate-3f.ini
```

Copy the candidate to the ESP and boot it. Save the current `tx.ini` first. After the test, restore the saved all-off config. Then remove power fully before you test another mask. A warm reboot can leave fuse-shadow state from the prior test.

After Linux starts, collect the result:

```sh
python3 tools/sm-tpc-lab/sm_tpc_lab.py collect \
  --plan /home/xrip/tmp/sm-tpc-lab/bdf04-gpc0/plan.json \
  --mask 0x3f \
  --opencl-benchmark /home/xrip/tmp/sm-tpc-lab/OpenCL-Benchmark-v2.1/bin/OpenCL-Benchmark \
  --results /home/xrip/tmp/sm-tpc-lab/bdf04-gpc0/results.json
```

The collector passes a mask only when the SM count and OpenCL compute-unit count match the expected topology. It also requires the census to observe every reported SM ID. OpenCL-Benchmark must compile and return an FP32 result. The target BDF must have no Xid in the current boot. The collector saves the census, `clinfo` output, benchmark output, and kernel log next to the result file. It needs `clinfo` and passwordless `sudo` for `journalctl`.

OpenCL-Benchmark estimates PCIe generation from measured bandwidth and assumes x16 width. Use the PCIe link checker for the negotiated link speed.

## Build the final multi-card profile

The pinned RC8 loader uses one shared GPC/TPC mask. The patch in `tools/sm-tpc-lab/nvuu-multi-bdf-tpc.patch` adds a comma-separated BDF allowlist. It also makes a requested GPC that is already active a no-op. This lets one config open different disabled GPC indices on different cards.

Apply the patch to NVUU commit `bcb392ef768c101e520447cb77a35af025fb11ce`. Then run:

```sh
cargo test -p txini
cargo test -p sim --test cmp_fuse
cargo efi-tx
```

The NVUU loader source uses GPL-2.0-only. This patch follows that license.

Create the final profile from result files that contain passing masks:

```sh
python3 tools/sm-tpc-lab/sm_tpc_lab.py profile \
  --template /home/xrip/tmp/cmp50hx-gpc4-first-half-20270101/tx.ini.before \
  --results /home/xrip/tmp/cmp50hx-gpc4-first-half-20270101/sm-tpc-lab-opencl-v2/bdf03-gpc4/results.json \
            /home/xrip/tmp/cmp50hx-gpc4-first-half-20270101/sm-tpc-lab-opencl-v2/bdf04-gpc0/results.json \
            /home/xrip/tmp/cmp50hx-gpc4-first-half-20270101/sm-tpc-lab-opencl-v2/bdf06-gpc5/results.json \
  --out /home/xrip/tmp/cmp50hx-gpc4-first-half-20270101/tx.ini.working
```

This profile combines the passing full-row tests on BDF03 and BDF06. It also selects BDF04 for `all-off` on its active GPCs.

```ini
select_bdf = 0000:03:00.0,0000:04:00.0,0000:06:00.0
gpc_unlock = GPC4,GPC5
tpc_unlock = all-off,GPC4.TPC0,GPC4.TPC1,GPC4.TPC2,GPC4.TPC3,GPC4.TPC4,GPC4.TPC5,GPC5.TPC0,GPC5.TPC1,GPC5.TPC2,GPC5.TPC3,GPC5.TPC4,GPC5.TPC5
```

This profile selects all three cards. It opens GPC4 on BDF03 and GPC5 on BDF06. It leaves BDF04/GPC0 closed. The `all-off` mode opens healthy OFF TPCs on BDF04's active GPCs. Other keys come from the supplied template.

## First combined boot

The first combined profile selected only BDF03 and BDF06. It also omitted `all-off`. The loader verified its post-FLR topology, but each selected card read back 34/36 TPC, or 68 SM.

The loader log showed these OFF masks before it changed the disabled GPC rows:

- BDF03/GPC0.TPC0
- BDF06/GPC0.TPC0 and GPC1.TPC0

The first profile did not change these masks. The log showed 28 active TPC before it opened the target GPC on each selected card. The boot had no Xid. I did not run OpenCL-Benchmark because the SM count did not match the expected count.

I added `all-off` to open those healthy OFF TPCs. I also added BDF04 to the allowlist without adding GPC0 to `gpc_unlock`. A cold boot then showed 70 SM on BDF03, 60 SM on BDF04, and 72 SM on BDF06. The SM-ID census and OpenCL-Benchmark v2.1 checks passed on all three cards.

## BDF04 follow-up

The single-TPC tests point to a GPC0-specific failure on BDF04. The safe profile is active again after a cold power cycle. It keeps GPC0 closed. The final OpenCL-Benchmark v2.1 checks passed on all three cards. Further GPC0 masks need a cold power cycle between tests because a warm reboot can retain shadows.
