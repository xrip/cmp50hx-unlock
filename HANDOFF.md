# CMP50HX handoff — 2026-10-10

## Status and purpose

Development is paused for transfer. The remote server has been restored and
released for other work. No new hardware experiment is pending or running.

This repository provides the CMP50HX/TU102 compute unlock through an EFI app,
and optional patched NVIDIA 610.43.03 Linux kernel modules. It also contains
verification tools, optional tuning and an idle P-state governor. The current
research target is **72 actually working SMs**, up from 56, by recovering eight
TPCs (16 SM). That target has **not** been reached. RT execution is also not
unlocked by changing a reported RT count.

## Architecture and existing work

- `efi-unlock/unlock50x_v1.c` and `blobs/`: the pre-OS unlock, shared by the
  Linux and Windows release bundles. Its measured compute result is documented
  in `efi-unlock/runs/20260910-ab-stock-vs-efi.md`.
- `efi-unlock/sign-efi.sh`: supports EFI signing. For a direct firmware boot
  entry, the signer must be enrolled in firmware `db`; MOK alone is insufficient.
  Optional Linux modules need their own kernel-trusted signature with Secure Boot.
- `build.sh`: downloads or accepts pinned driver source, checks provenance and
  builds patched modules. `install.sh` and `install-initramfs.sh` deploy them.
  The root Makefile builds release bundles; it is separate from the driver build.
- `patches/cmp50hx/01-cmp50-stockflow.patch`: bounded CMP-specific signed Booter
  transaction with stock signature restoration, guards and readbacks. This is
  the proven mechanism for privileged work; no successful extra-SM payload exists.
- Other card patches cover reported RT count, ReBAR, PCIe, P-state, P2P and
  profiling. `patches/common/01-nvidia-kernel-string-api.patch` handles shared
  kernel string API compatibility. This does not cover all DRM changes in 7.2.9.
- `verify/rm_issue_rate.c`: Linux RM GET queries with local ABI definitions and
  size assertions. `verify/verify.py` checks issue-rate values and the expected
  56-SM product counts; it is not a future 72-SM acceptance test.
- `idle-governor/cmp-governor.c`: C daemon using NVML/private NVAPI, with no shell
  helper in its main loop. `tuning/cmp-tune`: Python/NVML profile tool.
- `.github/workflows/release.yml`: builds EFI/Linux payload and Windows Go tools,
  checks the Linux self-extracting payload, and publishes tagged releases.

Recent history before this handoff includes `df2fe11` (IDA discoveries),
`189f937`/`baf7903` (kernel compatibility), `f587ec4`/`0127dd1` (profiling),
`4fdf7a5` (EFI signing), and `c8da6ed` (Linux P2P documentation).
P2P capability was reported by the driver; a CUDA peer-transfer benchmark was
not run. Keep that limit when describing support.

## Work preserved in this handoff

1. `findings.md`: chronological research evidence, experiments, corrections,
   hashes, recovery boots and inferred function roles. Earlier statements can be
   superseded by later results; use the final state below as the handoff baseline.
2. `verify/rm_issue_rate.c`: adds GR/GPU GET_TPC_RECONFIG_MASK, internal static
   floorsweeping GET, and architecture LITTER queries. The masks returned
   `NV_ERR_NOT_SUPPORTED (0x56)` on both cards; zero output fields are not valid
   mask evidence when the query failed. No SET control was added.
3. `research/2026-10-10-sm-handoff/`: preserves final probe preparation,
   deployment/recovery scripts, register reader and SM census from local scratch.
   These are host-specific experiment sources, not production installers. Their
   source/build dependencies remain on the original host; read their README.
4. Existing tuning edits align the optional governor and boot profile to
   2100 MHz, +200 core, +1000 memory, 170 W, and apply the boot profile to GPU
   ordinals 0 and 1. Docs now explain that idle entry clears the core offset and
   load entry restores it; memory offset and power remain applied. These defaults
   were pending at handoff start, and were not stress-tested in this validation.
   Ordinals can change and two cards are assumed by the boot unit. Do not present
   the profile as a safe universal choice.

No new unlock feature was implemented during handoff. The apparent pending
change in `cmp-governor.c` had no content diff; the existing source was compiled.

## What the SM research established

- TU102 architecture limits are six GPCs, six TPCs/GPC and two SMs/TPC. Both
  cards currently have five active GPCs and 28 TPCs (56 SM). The disabled physical
  GPC differs by card. Architectural capacity does not prove usable dormant silicon.
- GSP caches hardware topology; altering reported counts alone does not create
  execution resources. FECS reads `0x409604 & 0x1f` and per-logical-GPC TPC counts
  at `0x502608 + 0x8000*gpc`. The relevant count producer is still not identified.
- The GA100/CMP170HX commit `6c442eeb6448b97c803e72b61da344a39e0a26ab`
  uses different reconfiguration registers/layout. Its exact writes are not a
  TU102 patch. No further web lookup was performed for this handoff.
- Privileged A40 writes, full privilege-mask changes and completed stock ring
  replay left actual execution at 56 SM. Clean early snapshots found the restricted
  topology already present before the driver's first GSP/FwSec bootstrap.
- A prior SEC2/PTHERM sequence changed PTHERM from 0x2f to 0x3f, giving a writer
  positive control. It did not change the five-GPC ring or activate SMs.
- Native Booter reader PC `0x1196` returns a BAR0 read in r10; writer PC `0x10aa`
  uses the frame gadget at `0x1f89`. Mailbox output helper is `0x1cdd`, cleanup
  `0x7c43`. These are external Falcon PCs, not addresses in the GSP ELF.
- Probe159 mailbox control failed startup with 0x31. This value also occurs as
  a startup sentinel; a Falcon exception was not conclusively established.
- Probe160 (boot `e05ea0d6-8917-41a0-9642-1d1e4ec9e69b`) wrote raw mask
  `0x21c38=0` before owner release without the distinct reconfiguration window.
  Native and host readback remained 1. It did not settle the gated path.
- Probe161 (boot `6ce43e0b-6ca3-43a4-a8c5-cb4a1bb92bcc`) used the previous
  three-write layout: `0x210d8=0xff`, `0x21c38=0`, `0x21040=1`, then stock
  owner release and native readback. Mask remained 1; later retries saw PLM 0xff.
  The strict guard stopped target BDF03 GSP startup; control BDF04 stayed usable.
  Gate readback was not captured. This does not distinguish write rejection from
  restore/latch behavior before the read. RECONFIG_PLM and gate roles remain inferred.
- Old probes145–147 overwrote live stock owner-release frames and cannot support
  their original negative conclusions. Preserve stock frames and clean build state.
  A copied incremental tree previously reused stale experiment objects; source
  diffs alone do not prove the installed binary's behavior.

## Restored server state

Host: `xrip@192.168.1.224`; kernel `7.2.9-cmp50hx`; NVIDIA `610.43.03`.
Final verified boot: `050f9999-ab80-4a7f-9769-ef15495cd67c`.
Normal pre-experiment module hashes (called stock/vendor in the research logs;
this does not claim they are unmodified upstream modules):

| File | SHA256 |
|---|---|
| nvidia.ko | `4ab5759bc3c314b92ab39267f77e837a6af81cd2fc3e3ea9ce73f7b98ad0d937` |
| nvidia-uvm.ko | `0c23d098ff50e737b9d10e5a7af30a9cefc7d505c1fd41c08909ded8cf2924e9` |

Both cards were detected, idle with 0 MiB used, and had no current-boot Xid or
RM initialization error. Three 4096-block census launches per card observed IDs
0..55 on every pass: 12288 block observations per card. No extra SM was observed.
WoL on `enp6s0` was `g`, with sysfs wakeup enabled. No probe process remained.

| Readback | BDF03 | BDF04 |
|---|---|---|
| GPC disable | `0x10` | `0x1` |
| Raw TPC disables | `[1,2,0,0,0x3f,0]` | `[0x3f,1,1,0,0,0]` |
| Ring GPC count | 5 | 5 |
| `0x210d8` | `0xffffff8f` | `0xffffff8f` |
| `0x21040`, `0x2181c` | 0, 0 | 0, 0 |
| Six A40 words | all 0 | all 0 |
| `0x206f0` PTHERM | `0x2f` | `0x3e` |

This is the last hardware verification from this session, not a live promise
about later jobs. No additional remote test was run during the handoff.

## Build and validation

From the repo root on Linux:

```sh
# Optional driver module build; does not install or load it:
bash ./build.sh --card cmp50hx
# Or use --source-dir /path/to/pinned-driver-source

# EFI and complete release builds (need build-essential, gnu-efi; Windows bundle
# also needs Go 1.23+ and pwsh; see workflow for cross-platform packaging):
bash efi-unlock/build.sh
make release

python3 -m unittest discover -s userspace-patch/tests -v
gcc -std=c11 -O2 -Wall -Wextra -Werror verify/rm_issue_rate.c -o /tmp/rm_issue_rate
gcc -std=c11 -O2 -Wall -Wextra -Werror idle-governor/cmp-governor.c -ldl -o /tmp/cmp-governor
```

On an available Linux GPU host, `/tmp/rm_issue_rate NVIDIA_DEVICE_INDEX` emits
JSON for GET controls. Save it, then use `python3 verify/verify.py REPORT.json`.
The new mask GETs may be unsupported; inspect RM status. Check actual SM dispatch
with the census only after arranging host access; it launches GPU work.
Use PCI BDF to identify cards during experiments, not changing GPU ordinals.

Handoff validation results:

- Windows Python 3.14 unit tests: 6 run, 4 passed, 2 POSIX tests skipped.
- Ubuntu/WSL `python3 -m unittest discover -s userspace-patch/tests -v`: all 6 passed.
- Docker `strata-build:cuda13.3`, GCC 13.3.0: both C commands above passed with
  `-Wall -Wextra -Werror`. Read-only repo mount, no network or GPU attached.
- Python AST syntax check: 11 files passed (`verify.py`, `cmp-tune`, nine archived
  research scripts). This was parsing only; no experiment script was executed.
- WSL `bash -n` passed for `build.sh`, `install.sh`, `install-initramfs.sh`,
  `efi-unlock/{build,sign-efi,install-linux}.sh`, `tools/build-linux-installer.sh`,
  `idle-governor/cmp-idle-governor.sh`, and `userspace-patch/run_patched.sh`.
- WSL `bash efi-unlock/build.sh` stopped with missing `/usr/include/efi` headers
  (exit 1). Full EFI/release build was not completed in this handoff; no dependency
  install was made. WSL lacks GCC/make and matching kernel build headers.
- Full 7.2.9 driver build is not a handoff pass: earlier experiments built only
  nvidia/UVM because unrelated DRM API changes block the broader build.
- `git diff --check` passed. Selected source copies matched their originals
  after newline normalization. A private-key/token marker scan found no matches
  in reviewed source/docs; this was a limited scan, not a security audit.

## External state and intentionally uncommitted files

- Nested repo `.analysis-tmp/` remains uncommitted: historical scripts, snapshots,
  firmware dumps, build dependencies and experiment artifacts. It was not deleted.
  Final source scripts were copied to `research/2026-10-10-sm-handoff/` and committed.
  Do not add the whole scratch directory or its firmware/build outputs to Git.
- IDA database is outside this repo at
  `C:\Users\xr1p\CLionProjects\cmpunlocker\decompil\gsp_tu10x_610.43.03.elf.i64`.
  It was saved through IDA MCP. Names/parameters/comments and probe metadata live
  there; external Falcon locations are recorded in `$ cmp50hx.*` netnodes.
  Probe160's boot ID was corrected during handoff. No parent-repo commit was made.
  Preserve/copy this IDB separately when transferring the project.
- The parent repository has other pending source/docs and artifacts unrelated to
  this nested handoff. They were left untouched and are outside its commits.
- Remote evidence remains under `/home/xrip/tmp`: final probes at
  `cmp50-sec2-native-write-readback-20261010`,
  `cmp50-sec2-tpc-mask-plm-before-owner-release-20261010`, and
  `cmp50-sec2-fuse-window-tpc-mask-20261010` contain source/build logs, generated
  patches, manifests and deployment backups. Final helper copies are in
  `cmp50-handoff-20261010`. Normal-module recovery copies are in
  `cmp50-gpc-count6-20261009/deploy/stock`.

## Next work, in priority order

1. Keep the server in its restored state for other tasks. Obtain a new agreed
   hardware window before any driver replacement, reboot or GPU experiment.
2. Read the final findings and inspect saved IDB metadata. Verify every inferred
   register/function role against structural xrefs, callers and actual read paths.
3. Trace topology production before driver bootstrap: VBIOS/PMU reset, handshake,
   fuse/shadow transfer and routing. Identify latch timing rather than guessing
   a count overwrite. Resolve the missing writer/producer for FECS count inputs.
4. If a new mechanism is found, design one bounded change with immediate privileged
   readback before owner release, a working positive control, BDF guard, preserved
   stock frames and exact-hash rollback. Separate rejected write from later restore.
   Clean-build and audit binary markers before installing any probe.
5. Acceptance needs consistent topology/routing plus actual SM-ID execution beyond
   the existing 56, then correctness/load checks without new Xid/init faults.
   A report of 72 alone is insufficient. RT capability remains a separate question.
6. Validate optional tuning defaults on the intended cards in a later window;
   review ordinal assumptions. Complete full EFI/release and matching-kernel builds
   in a prepared environment before making a new release claim.

No usable +16-SM patch is ready for installation. Current negative results do
not prove that dormant SMs are physically recoverable or physically impossible.
