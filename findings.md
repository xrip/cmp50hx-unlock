# Findings

> **Status note:** this is a chronological research log. Statements that real
> RT is unavailable describe the state before the Row-0/1 re-sense and the
> `OPT_SM_TTU_EN` (`0x21168`) fuse-shadow write were proved. The second-stage
> EFI now enables physical RT/TTU on CMP 50HX together with NVENC/NVDEC;
> current mechanism, validation, and benchmarks are in
> [docs/RT_UNLOCK.md](docs/RT_UNLOCK.md).

## TU102 debug Booter plaintext and native BAR0 read helper (2026-10-09)

The generated 610.43.03 TU102 archive has a real `IMAGE_DBG`, despite the local
EFI `booter_ucode_dbg.bin` being entirely zero. The real debug image SHA256 is
`d76aa5d9c2a58fb7e982ec5a8a6c0ac8e2209c7ff069dc8c60209d3d0628205e`.
The public numbered debug-key pattern is recorded in
[nvlight's pinned research gist](https://gist.github.com/nvlight/fc7479629b0ace094873e58ba7d75eb2/fbb4f7b64acf6233bc6b87d2453ddf8ce5fc58e2).
For this TU102 image, index **6**, key
`06efcdab896745231032547698badcfe`, decrypts `0x100..0x84ff` with AES-128-ECB.
The clear secure-body SHA256 is
`27e7d89337005750d7f8b1420bef3004e5436dea4b77f1e086d1d6734ff462ab`.
Validation includes the `mov r9,0xfffc; mov sp,r9` entry, zero trailing padding,
and the known stockflow gadget bytes and roles at `0xc1d`, `0xcbd`, `0x10aa`,
and `0x1f89`. Production ciphertext has not been decrypted; full debug/prod
equivalence is not proved by these checks.

Script `.analysis-tmp/143-debug-booter-key-check.py` performs the bounded offline
key-encoding check. Script `.analysis-tmp/144-decrypt-tu102-debug-booter.py`
reproduces the plaintext, disassembly and provenance manifest in
`.analysis-tmp/144-tu102-debug-booter/`. Full clear code (including NS prefix)
SHA256: `d1b3cf1753bd5ace716482aa62dfb003ba9d3bf46373365251e5dc2b7c454692`.

The decrypted function at Falcon PC **`0x1196`** takes a BAR0 byte address in
`r10`, writes it to Falcon I-space `0x1c100`, issues read command `0x800000f1`
at `0x1c000`, waits through `0x1064`, and returns the `0x1c200` result in `r10`.
It preserves caller `r0/r1`; its canary is DMEM `0x6140` and its epilogue at
`0x1218` is `mpopaddret r1,4`. BADF reads can enter its error/exit path, and
the shared busy wait has no local deadline. The known writer at `0x10aa` uses
the same interface with command `0x800000f2`. This yields a concrete native
read candidate; it has not yet been verified on production hardware.

The native completion scrub at `0x7d0a` zeros all 64 KiB of DMEM. A DMEM-only
result would therefore be lost on that path. The currently used exit PC
`0x7d34` skips this scrub. Host visibility and the result sink still need
explicit checks. All aliases, arguments and caveats are saved in IDB netnode
`$ cmp50hx.tu102_debug_booter_plaintext`; these external Falcon PCs are not
GSP virtual addresses.

### Production read probe attempt 145

The first clean module build used a bounded 19-word ROP frame, called the
native reader for known stock `RECONFIG_PLM` at `0x210d8`, and sent its result to
SEC2 mailbox 1 through the known writer. Its frame preserved the 28-word stock
cleanup. The host booted it and logged the payload marker. The later mailbox
readback ran after `kgspCmp50SanitizeSec2AfterExploit`; mailbox 1 was then zero,
while the host PLM read `0xffffff8f`. This sample cannot show whether the read
frame produced the expected value because SEC2 sanitation resets the mailbox.
Both GPUs remained at 56 SM with no `Xid` or `RmInitAdapter` error. Stock
modules were restored and verified after boot
`9035391a-778b-4259-a333-7e6fcf1fd8b1`.

Probe 146 keeps the same bounded read, but logs mailbox 1 inside
`kgspExecuteBooterLoad_TU102` just after Booter return, before a later SEC2
reset can erase it. It also retains the post-sanitize log to show the reset.
The clean build passed (`nvidia.ko` SHA256
`6b87f9b6b7415e52c252bed683fbb36638195134afc56a80abe61f33167167ad`). On
boot `2f977368-1475-4a2c-8880-b11c4d8249bf`, the immediate Booter-wrapper log
read mailbox 1 as zero; the host still read PLM `0xffffff8f`. So the expected
value did not reach that sink. Both cards remained at 56 SM in three census
passes, with no Xid or RM initialization error. The stock `nvidia` and UVM
modules were restored and their hashes verified after reboot
`a10e5d82-83e4-46f2-8f62-37059c401ed2`; both GPUs are idle, with no current-boot
Xid or RM initialization error. The immediate sample means the read chain or
its output path still needs correction; it does not establish that the reader
itself is inaccessible. Results are saved in IDB netnode
`$ cmp50hx.native_read_probe_results`.

Probe 145 and 146 sources, builds, manifests and recovery copies are under
`/home/xrip/tmp/cmp50-sec2-native-read-20261009/` and
`/home/xrip/tmp/cmp50-sec2-native-read-20261009-v2/`.

### Fixed-writer control probe 147

Probe 146's `mailbox1=0` could mean the reader failed or the chain never reached
the writer. Probe 147 removed the reader and sent fixed value `0x51a7cafe`
through the same `0xCBD -> 0x1f89 -> 0x10aa` chain to SEC2 mailbox 1. Its payload
marker appeared, but the immediate post-Booter mailbox log still read zero.
This shows that the read helper alone does not explain the failed readback: the
current chain entry, frame placement, or writer path is also wrong or unproven.
Both GPUs remained at 56 SM in three census passes with no Xid or RM init error.
Stock `nvidia` and UVM modules were restored and their hashes verified after
boot `08683d21-0283-4c74-9263-1adb02799726`; both GPUs are idle and the current
kernel log has no Xid or RM init error. Probe 147 artifacts are under
`/home/xrip/tmp/cmp50-sec2-native-writer-20261009/`.

## Corrected SEC2 read frame and post-owner writer control (2026-10-09)

Disassembly shows probes 145-147 altered live stock data. The preexisting chain
at `0xbcf0..0xbd04` writes SEC2 reset PLM; `0xbcfc` must stay zero. At `0xbd08`
the stock return PC is `0x5ff`, which pops the mutex-release arguments. The
release routine ends at `0xd63` with `mpopaddret r5,8`, skips padding/canary at
`0xbd48/0xbd4c`, then returns to `0xcbd` at `0xbd50`. Those earlier mailbox
samples cannot validate the reader or writer.

Probe 148 kept the entire `0xbd08..0xbd4c` owner-release sequence and `0xbcfc`
unchanged, set the post-release r0 slot at `0xbd44` to `0x210d8`, and put the
read/write frame at `0xbd50`. The immediate mailbox was still zero. Probe 149
used the same post-release entry with fixed marker `0x51a7cafe` through
`0x1f89 -> 0x10aa`; its immediate mailbox was also zero. The marker in the
driver log only proves buffer preparation. ROP execution and writer output
remain unproved.

Both probes retained 56 observed SM per card through three passes, no Xid or RM
init error, and zero MiB in use. After probe 149 the stock module hashes were
restored and verified at boot
`559d848e-8f08-44ff-ace9-3dfb2f84fcb6`. Reproducible probe files are under
`/home/xrip/tmp/cmp50-sec2-native-read-20261009-v3/` and
`/home/xrip/tmp/cmp50-sec2-native-writer-20261009-v2/`.

Probe 151 confirms the native reader. It read PLM register `0x210d8` into r10,
then used the stock CSB mailbox-zero writer to return the value. The Booter
mailbox was `0xffffff8f`, matching the host's independent PLM read in the same
log. GSP rejected the nonzero mailbox status, as expected. I restored the stock
modules and rebooted. At boot `6d52fc99-90ac-4ddd-920c-3896b8bdd22b`, both
stock module hashes matched their known-good values; both GPUs had zero MiB in
use, no Xid/RM init error, and 56 observed SM each in three census passes.
Probe 151 files are under
`/home/xrip/tmp/cmp50-sec2-mailbox-readback-20261010/`.

The host log gives direct confirmation that Falcon PC `0x1196` returned the
register data, rather than a constant or a status code: its mailbox-zero value
matched the independent CPU read of `0x210d8` exactly. The read control flow
and signature-buffer handoff are now proven; using mailbox 0 as a result path
still requires a host-side status capture for nonzero values.

## Host-to-Booter signature data path (2026-10-10)

The installed 610.43.03 file `/lib/firmware/nvidia/610.43.03/gsp_tu10x.bin`
contains `.fwsignature_tu10x` at file offset `0x1bfce36`, size `0x1000`,
SHA256 `f5020943a001134927f247f5d9aeccb38a51111fcd490bc91eade76c6e1f437e`.
The driver forms this name from `.fwsignature_` plus the TU10x chip-family
name. `_kgspFwContainerGetSection` returns the raw section bytes and exact
size. `_kgspCreateSignatureMemdesc` normally aligns to 256 and copies them
unchanged; the CMP50 path allocates `0xfa00`, saves the original `0x1000`-byte
section in `pStockSignatureData`, fills the expanded buffer with `0xCBD`, then
writes its header and ROP payload. TU102 records the buffer's physical address
and size in WPR metadata as `sysmemAddrOfSignature` and `sizeOfSignature`.

The installed Booter source comment pairs signature offset `0x1100` with SEC2
DMEM `0x1700`, so the byte map is signature offset plus `0x600`; offset
`0xbd50` maps to DMEM `0xc350`. The local IDA input
`gsp_tu10x_610.43.03.elf` is only the stripped inner RISC-V ELF and has no
signature section. The outer installed `gsp_tu10x.bin` is the firmware container.

The local IDA input `gsp_tu10x_610.43.03.elf` is a stripped RISC-V ELF, not the
packaged firmware container: its 37 section headers contain no
`.fwsignature_*` section. It cannot supply the missing signature-section bytes.
The transfer helpers seen at Booter PCs `0x4d4` and `0x7bc0` use XFER base/target
state; their source, destination and direction still need to be traced at the
actual `0xbd50` handoff. This source-level path is recorded in IDB netnode
`$ cmp50hx.signature_section_path`.

## Native Booter register read verified (2026-10-10)

Probe 151 reaches the stock tail at signature offset `0xbd50`, calls the
decrypted native read helper at Falcon PC `0x1196` for BAR0 register `0x210d8`,
and returns r10 through the stock CSB mailbox-zero writer at `0x1cdd`. The
Booter reported `mailbox0=0xffffff8f`; an independent host read of `0x210d8`
in the same boot also returned `0xffffff8f`. This confirms the native read and
the post-owner-release ROP entry. The driver rejects that nonzero mailbox value
and fails GSP init on BDF `03:00.0`, so the observation probe does not provide
a normal usable boot.

I restored the stock modules and rebooted. At boot
`6d52fc99-90ac-4ddd-920c-3896b8bdd22b`, both stock module hashes matched, both
GPUs were idle, there were no Xid or RM init errors, and the SM-ID census saw
56 SM on each card in all three passes. Probe 151 files are under
`/home/xrip/tmp/cmp50-sec2-mailbox-readback-20261010/`.

Probe 153 first read `0x21c38` on both cards through the native helper. SEC2
returned `0x1` for BDF `03:00.0` and `0x3f` for BDF `04:00.0`; both matched the
host's topology table. The nonzero results stopped GSP startup. Probe 155 moved
the match check into the fresh-WPR helper used by this CMP50 path. It logged
both matching values, cleared each SEC2 mailbox only after the host read
matched, then completed GSP startup. On boot
`7f7e5f0d-dc6e-40da-801a-4e46818e7ebc`, both GPUs were idle, had no Xid or RM
init error, and returned 56 SM in three census passes. This proves a reusable
native read path for BAR0 topology registers. Probe 153 and 155 artifacts are
under `/home/xrip/tmp/cmp50-sec2-mask-readback-20261010/` and
`/home/xrip/tmp/cmp50-sec2-mask-readback-20261010-v2/`.

The six stock masks on BDF `03:00.0` are `[1, 2, 0, 0, 0x3f, 0]`; on
`04:00.0` they are `[0x3f, 1, 1, 0, 0, 0]`. Each row is six TPC-disable bits.
Each card therefore has eight disabled TPCs out of 36, leaving 28 TPCs and 56
SM. TU102 has two SM per TPC. Each card also has one GPC-disabled bit and a
five-GPC ring. The `0xa40` override and shadow-disable rows all read zero.

Native SEC2 reads independently confirmed every nonzero TPC-disable mask:
GPC0 returned `1`/`0x3f` on BDFs `03:00.0`/`04:00.0`; GPC1 returned `2`/`1`;
GPC4 returned `0x3f`/`0`; GPC2 returned `0`/`1`. Each result matched the host
read, and the fresh-WPR handler cleared mailbox 0 only after a match, allowing
GSP startup to complete. GPC3 and GPC5 masks are zero on both cards in the host
read. With one SM pair per TPC, eight disabled TPCs account for the 16-SM gap.

Probe 156-158 all left both cards healthy at 56 SM and ring count five. Boot
`209c8762-2adf-4a0d-bf2d-e97c96fcbbf1` is running the readback driver
(`nvidia.ko` SHA256 `a74b83fc0be561b5267683df0e55ac63532d11606e6323b62851030b12566fd2`);
the fresh stock topology read on that same boot matches the masks above. No
topology registers were written by these probes.

Probe 156 read GPC1 TPC-disable mask `0x21c3c` through SEC2 on both cards.
Mailbox and host reads matched: BDF `03:00.0` returned `0x2`; BDF `04:00.0`
returned `0x1`. The fresh-WPR check cleared the matched mailbox status, so GSP
initialized normally. Both cards returned 56 SM in three passes with no Xid or
RM-init error. Probe 156 artifacts are under
`/home/xrip/tmp/cmp50-sec2-fresh-meta-gpc1-readback-20261010/`.

Probe 157 read GPC4 mask `0x21c48` on both cards. SEC2 and host reads matched:
BDF `03:00.0` returned `0x3f`, BDF `04:00.0` returned zero. Fresh-WPR mailbox
recovery let both GSP instances finish startup. The SM census remained 56 per
card in three passes, with no Xid or RM-init error. The probe modules are still
installed at boot `073c768e-a271-4d3a-b4a0-8ff5adff7d95`; source and backup
files are under `/home/xrip/tmp/cmp50-sec2-fresh-meta-gpc4-readback-20261010/`.

## SEC2 Booter read access and post-probe health (2026-10-09)

The extracted TU102 production Booter equals `efi-unlock/blobs/booter_ucode_prod.bin`
(SHA256 `e0f0fc93da097b5b68e5af3adb58b2235ed1fad5fce0b23592d3895af44cb743`).
Its secure code begins at `0x100`, with size `0x8400`; the archive body is
ciphertext. It cannot supply a new register-read gadget by direct disassembly.

Probe 141 found SEC2 not stopped on either card, but its entry register returned
`BADF5108`. The current SEC2 image was not identified as the Booter. Probe 142
sampled 128 bytes at physical IMEM offsets `0` and `0x1f00` on both cards.
Every data-port reply was `BADF5408`, without index advance. These are invalid
access replies, not code. Both saved code-port indices were restored to zero.
No reset, firmware upload, or driver replacement was made by these probes.
Artifacts: `.analysis-tmp/141-sec2-state.json` and
`.analysis-tmp/142-sec2-imem.json`; scripts with the same numbers reproduce them.

The subsequent live check retained boot ID
`821390d4-5b5f-4888-ac1e-af6205853df1`. Both GPUs had zero MiB in use before
the census. Each card executed on 56 distinct SM in each of three passes,
with 12,288 block observations per card. The current kernel log contained no
`NVRM: Xid` or `RmInitAdapter` errors. The first log filter failed because
remote `rg` was absent; a second check fetched the log and filtered it locally.

The scoped local artifact search found no decrypted Booter dump. Published
TU102 headers define IMEMC `SECURE` at bit 28, and the kernel GSP uploader uses
it for **writes**. This is not evidence of a readable secure code port or a
privilege-mask address. A proved plaintext image or a supported secure read
path remains necessary before selecting new Falcon gadget PCs. These results
are also stored in IDB netnode `$ cmp50hx.sec2_booter_read_access`.

## EFI signing and Secure Boot

The unlock EFI is launched directly by firmware, so Secure Boot checks its
signer against UEFI `db`; MOK alone does not authorize this boot entry. A
signature table confirms that an image is signed, but only firmware can confirm
that the signer is trusted. Signing the EFI does not sign the patched Linux
kernel modules, which need their own trusted signature.

Evidence: [Cyridd/cmpunlocker Secure Boot guide](https://github.com/Cyridd/cmpunlocker/blob/main/windows/README.md#secure-boot) and this project's direct `efibootmgr` EFI entry.

## CMP170HX SM reconfiguration lead

The upstream [commit `6c442eeb`](https://github.com/amoghmunikote/cmpunlocker/commit/6c442eeb6448b97c803e72b61da344a39e0a26ab) opens the GA100 `RECONFIG_PLM`, then writes `0xff` to eight per-GPC registers at `0x00820a40 + gpc * 4` and logs status at `0x00820c38 + gpc * 4`. Its PR title says `+4 more SMs`; the PR comment confirms both CMP170HX PCI IDs enter the code path, but the commit and comment do not include before/after SM-count evidence.

This does not port directly to this project's CMP50HX: it is TU102/Turing with 56 active SMs, while the source patch is for GA100 and hard-codes eight GPCs. NVIDIA's Turing whitepaper describes full TU102 as six GPCs and 72 SMs, so 16 is the theoretical gap only; it is not evidence those units are recoverable. Existing CMP50HX notes classify extra SMs as a fuse/configuration boundary. A TU102 register and timing audit is needed before any write patch.

There is also conflicting public evidence for normal CMP170HX cards: a separate [GA100 topology audit](https://github.com/Consensus-Protocol/cmp170hx/blob/main/docs/hardware/ga100-silicon.md) reports 70 SM at the fuse floor and per-GPC `RECONF_OVR` reads of zero on its surveyed cards. Treat the upstream +4 result as card-specific until a matching before/after capture is recorded. No hardware test was run for this audit.

## TU102 reconfiguration source path (local, read-only)

The NVIDIA Open 610.43.03 source has a `DEBUG`/`DEVELOP`-only query for a TPC reconfiguration mask. `subdeviceCtrlCmdGpuGetTpcReconfigMask_IMPL` passes a GPC index to physical RM using `NV2080_CTRL_CMD_GR_GET_TPC_RECONFIG_MASK` (`0x2080123b`) and returns the result. Its public 24-byte structure is `{gpc, tpcReconfigMask, grRouteInfo}`. The GSP control table maps that command to `nv2080CtrlGrGetTpcReconfigMask_handler` at `0x52de954`, but the GSP body reads a generic count/key/value table from an opaque per-GR cache. Its input interpretation does not match the public structure, so the returned data source remains unresolved. It contains no direct MMIO write and is not an activation control.

The matching local IDA database is `decompil/gsp_tu10x_610.43.03.elf.i64`. IDA MCP is now attached and has the matching database loaded.

## TU102 GSP IDA pass

`kgraphicsGetActiveTpcCount_inferred` reads cached GR static-info entry 24; it does not read or write a TPC reconfiguration register. `kgraphicsGetRtCoreCount_TU102_inferred` checks OBJFUSE ID `0xFF00008E`, then reports two RT cores per active TPC. `kgraphicsApplyInitOverrides_inferred` calls the SM speed-select callback, which writes register-map IDs `0x9664` and `0x966c`; this changes issue/speed selection, not TPC topology.

The TU102 610.43.03 source exposes a DEBUG/DEVELOP-only read of `NV2080_CTRL_CMD_GR_GET_TPC_RECONFIG_MASK` (`0x2080123b`) per GPC. The GSP command row at `0x4060f18` confirms a 0x18-byte parameter block and handler pointer `0x52de954`. The handler reads a private count/key/value table rather than visibly using the documented `{gpc, mask, route}` fields. `kgraphicsPopulateStaticQueryCache_TU102_inferred` at `0x52ea1c0` fills cache slot `+0x2990` from internal command `0x20800B03`, whose SDK record is explicitly an SM issue-rate-modifier list. Its keys `0..0xC` name FMLA16, DP, FMLA32, FFMA, IMLA0..4, FP16, FP32, DFMA, and DMLA speed controls. This key domain is not a per-GPC TPC reconfiguration mask, so the private handler path does not provide a verified TPC mask even if the control is enabled. IDA searches found no direct `0x820a40` or `0x820c38` reference. No dedicated TU102 TPC-reconfiguration writer or matching PLM sequence has been identified. A generic OBJFUSE aperture writer exists (below), but no traced caller targets the per-GPC TPC-mask offsets and its hardware effect is unverified. No GPU write was attempted during this audit.

On 2026-10-10, three read-only controls were queried on both CMP50HX GPUs: `GR_GET_TPC_RECONFIG_MASK` (`0x2080123b`), `GPU_GET_TPC_RECONFIG_MASK` (`0x208001e7`), and internal `GET_FLOORSWEEPING_MASKS` (`0x20800a26`). All returned `NV_ERR_NOT_SUPPORTED` (`0x00000056`, “Call not supported”); their printed zero masks are initialized output fields after failure, not valid fuse or reconfiguration data. `GR_GET_INFO` at the same time reported `GPU_CORE_COUNT=3584`, `TENSOR_CORE_COUNT=448`, and `RT_CORE_COUNT=56`, which align with 28 active TPCs / 56 SM. It also reports `LITTER_NUM_GPCS=6`, `LITTER_NUM_TPC_PER_GPC=6`, and `LITTER_NUM_SM_PER_TPC=2` as architectural capacities; these maxima do not show six active GPCs or prove disabled TPCs are usable. The release RM exposes no usable per-GPC reconfiguration or floorsweeping masks on these TU102 cards.

### TPC mask production and cache path

GSP handler `nv2080CtrlInternalStaticKgrGetFloorsweepingMasks_handler` at `0x5233ab0` serves internal control `0x20800A26` and returns the `0x29c0` floorsweeping record. It obtains `gpcMask` through `pEngineState + 0x120` and each `tpcMask[gpc]` through `pEngineState + 0x128`. The `OBJGPU.pEngineState` pointer at `+0x1ee8` matches the private `GraphicsManager` NVOC class (ID `0x2f465a`, allocation size `0xc38`); the class constructor and HAL table are recovered in IDA.

For the TU10x implementation IDs listed in `g_hal_archimpl.h` (TU102=2, TU104=4, TU106=6), the `GraphicsManager` HAL table installs `graphicsManagerGetActiveTpcMask_TU102_inferred` at slot `+0x128`. That method reads relative fuse offset `0x0c38 + 4*gpc` through `OBJFUSE.pFn0x100`. The TU102 fuse resolver adds `0x21000`, so the read is BAR0 `0x21c38 + 4*gpc`. The callback returns `(~rawFuseWord) & ((1 << numTpcsForGpc) - 1)`. This is the driver’s active TPC mask from fuse state; the method only reads and reports it.

An alternate HAL implementation at `0x52f623c` uses indexed OBJFUSE query ID `0xFF0000AD`, but the TU102 OBJFUSE table binds its `+0x120` slot to a stub that returns `NV_ERR_NOT_SUPPORTED`; the Turing method table selects the direct `0x21c38 + 4*gpc` fuse reader. The public TU102 `dev_fuse.h` does not name the per-GPC word, so its fuse-field meaning is inferred from the HAL callback’s use and bit operations. The handler only produces output data; it contains no topology-register write.

Host RM then copies `kgraphicsGetStaticInfo(...)->floorsweepingMasks` into `legacyKgraphicsStaticInfo` in `kgrmgrSetLegacyKgraphicsStaticInfo_IMPL`; `kgrmgrGetLegacyTpcMask_IMPL` returns the cached `tpcMask[gpcId]`. Thus ordinary `GET_TPC_MASK` reports the mask already collected by GSP. The separate DEBUG/DEVELOP `GET_TPC_RECONFIG_MASK` is a read-only API, but its GSP handler's cache-backed implementation does not match the documented input structure. Do not use its result as a physical register read until the cache producer and parameter mismatch are explained.

The local 610.43.03 source search found no setter for the TPC reconfiguration mask. Searches of TU102 `dev_fuse.h` and the shared GV100 `dev_graphics_nobundle.h` found no named TPC/GPC floor or reconfiguration fields. The fuse-derived mask path is mapped, but the generic OBJFUSE aperture writer is only a candidate software path: no Turing register that overrides fused TPC bits or makes spare units active has been identified. Do not use GA100 addresses as a Turing write recipe.

### OBJFUSE write-path audit

IDA maps the generic `gpuWriteRegViaAperture_inferred` helper at `0x5184e3c`. For TU102 HalVarIdx 37, the OBJFUSE table selects `objfuseInitializeAccessSizeFlagsTable_inferred` at `+0x270` and `objfuseGetApertureRange_TU102_inferred` at `+0x278`; the range callback returns BAR0 base `0x21000` and size `0x1000`. If the `+0x270` method runs successfully, it builds a child ResourceTree view under OBJGPU route 0. The view inherits a backing slot pointing to `OBJGPU.pBar0Mapping`.

The descriptor-owner write route is now traced: secondary-view slot `+0x40` reaches the adjustor thunk at `0x5947d58`, then the primary view's `+0xB0` Write32 method, then `gpuResourceTreeWriteViewBackingTableTyped_inferred`. Its fallback store dereferences the inherited backing slot and writes through the mapped BAR0 base. Thus the GSP has a software path that can attempt a store to BAR0 `0x21C38` for relative selector `0xC38` once the descriptor view is populated. The TU10x `pFn0x108` offset policy does not block `0xC38..0xCB7`; `OBJGPU.pRegisterAccess` is a separate register-access/JTAG gate.

Runtime setup remains uncertain. The only direct in-code invocation found for `OBJFUSE+0x270` is `objfuseInitializeFubAccessSizeFlags_inferred`, which has no code or data xrefs. No normal-boot invocation of the descriptor initializer or stock write caller targeting the TPC-mask words has been confirmed. Hardware acceptance and any topology effect remain unproved; this pass made no GPU write.

The other list-style override writer is now identified as the GA100 NVOC index-42 TPC disable-mask path. TU102 index 37 gets a no-op at the corresponding method slot; hardware implementation `2` must not be substituted for NVOC index `37`. It writes relative offsets `4 * (entryIndex + 526)`, beginning at `0x838`, matching a stock-cleared TU102 shadow bank. The algorithm rebuilds disable masks from `active | old_override`, so it can restore old software-disabled bits but does not create a bit absent from both inputs. TU102 latch/gate semantics and any hardware enable capability remain unproven. A separate signed-Booter experiment wrote `0x21168` and read back zero before and after GSP; that is a different register and does not answer whether `0x21C38` is writable ([experiment](../experiments/cmp50-rt-fuse-booter/README.md)).

No Turing topology override is implemented. No hardware write or test was done during this pass.

### Generic writer reachability

The six actual callsites of `gpuWriteRegViaAperture_inferred` separate into fixed register writes and one firmware-field path. The fixed writes target relative `0x57C`, `0x3808`, SM speed-select fields `0x381C/0x3820`, and the unrelated list range `0x838..0x934`. The dynamic route is `applyIndexedFirmwareRegFields_TU102_inferred` (`0x4E31768`) → `objfuseRelativeRegAccessDispatch_TU102_inferred` (`0x4E30B94`). It reads `1b1w` directory entries and `1b3d` records from VBIOS, then sends the record's BAR0 offset through the OBJFUSE gate and aperture writer. The dispatcher has separate read and write modes: `a3=0` reads; `a3=1` sends `a4` as the write value. All statically found callers pass `a3=0` (including its internal recursion); neither stock ROM table has a TPC-mask record. The software write branch exists, but no stock trigger reaches it for `0xC38`.

IDA found seven code references to `applyIndexedFirmwareRegFields_TU102_inferred` and no data references that register it as a method pointer. The known calls are internal reads; no exposed control path to its write mode was found.

I decoded the indexed table selected by the local BIT `V` entry in both stock ROMs. The CMP50HX table uses index bases `0x5045` and `0x4F72`, with headers `[16,3,17]` and `[16,13,16]`; it has 17 `1b1w` rows and 16 unique `1b3d` records. The RTX 2080 Ti table uses bases `0x4F8E` and `0x4EC8`, with headers `[16,3,16]` and `[16,13,15]`. The record address fields include `0x214A0`, `0x214A4`, `0x214A8`, `0x212D4`, `0x21E08`, `0x21E0C`, `0x21E1C`, `0x21178`, and `0x214AC`; neither table targets `0x21C38..0x21C4C` or relative `0xC38..0xC4C`. The existing VBIOS parser does not handle these indexed records; this pass decoded them directly from the BIT fields and GSP format reader.

ROM inputs: `CMP50HX.90.02.60.00.1A.live.rom` SHA-256 `8A050986408828EC68C1B938E4BB95D2B901498915F5B2F4EA967A4986178780`; `MSI.RTX2080Ti.11264.200203.rom` SHA-256 `7E0F0F18564B7D3C7A2A5D0DED76B5C01E00FB13B33F2CCF0D2191B6518F5B81`.

The GSP's active TPC mask is `(~rawFuseWord) & mask`, so clearing a C38 fuse-shadow bit would increase the reported active mask if the hardware accepts the write. Current read-only captures now contain all six per-GPC words for both CMP50HX cards; their masks differ by card. No hardware evidence shows that the fuse shadow is writable, and the eight-TPC deficit does not establish that all eight disabled units can be restored.

The direct generic writer could be called with relative offset `0xC38 + 4*gpc` and a chosen value, but no valid value is known. The indexed-VBIOS route would also need a mode-1 caller and accepted records; current callers use read mode, and both stock ROMs lack these addresses. The descriptor view's static callback selection is confirmed, but its normal-boot initialization and hardware response are not. No unlock patch is ready for hardware testing.

The TU102 `pFn0x130` range gate is `objfuseRegisterRangeGate_TU102_inferred` at `0x5184774`. It checks the raw BAR0 offset from the `1b3d` record against `[base, base + 0x6000]`, except when the record's dword `+0x7C` equals the special descriptor value. In the dispatcher, a separate callback through `OBJGPU+0x318` supplies a base that is subtracted from the record's raw BAR0 address. Separately, the `+0x278` access-size/flags provider confirms the ResourceTree view base `0x21000` and length `0x1000`. The public header has a one-argument `gpuGetPrimaryFuseBaseAddr` method with matching semantics, but the exact GSP slot-to-symbol mapping remains unconfirmed. The record dword `+0x7C` selection remains unresolved. `0x21C38` falls inside the checked fuse-window range, but neither the gate nor the view proves hardware accepts a write.

The normal OBJFUSE constructor clears its `0x360`-byte object before the method table is installed. The HalVarIdx-37 table installs the `+0x270` initializer; if invoked, it sets count `1`, allocates an 0x88-byte ResourceTree view and an 8-byte key table, asks `+0x278` for `0x21000/0x1000`, then sets the `(0,0)` key pair. The only direct slot caller found is the unreferenced FUB helper above. Therefore the runtime fields at `+0x324/+0x328/+0x330` are not proven populated during normal boot. The view's own selector base at `+0x7C` is `0x21000`; the separate `1b3d` record dword `+0x7C` remains unresolved.

The FUB helper reads `RMRunFub` and `RMFubUseCaseMask` into OBJFUSE fields `+0x318/+0x31C`, then invokes OBJFUSE `+0x270`. For HalVarIdx 37, `+0x270` is the access-size/flags initializer, not `loc_519BD98`; the latter belongs to other selector paths. This helper has no code or data xrefs. The separate metadata slot `+0x298` remains bound to the unsupported stub `0x59242E0` for HalVarIdx 37, so the indexed metadata table path is still unavailable.

The GSP `.rodata` table at `0x40B65F0` has 86 records of 24 bytes. Its callback, `objfuseGetAccessMetadataTable_TU10x_inferred` at `0x51785A8`, returns that address and the count. The rows include candidate pairs `(0xC38, 0x3C08)` and `(0xC38, 0x3C18)`, plus matching `0xC3C/0xC40/0xC44` rows and all-ones fields. The OBJFUSE initializer references the callback in three variant branches, but the TU102 `HalVarIdx 37` selector (low five bits `5`) installs `objfuseAccessMetadataTableUnsupported_stub` (`0x59242E0`) at slot `+0x298`. The table is in the combined GSP image but is not selected on this TU102 path. Row meanings remain unknown; this is not evidence of an accepted fuse write or SM recovery.

A separate public `NV2080_CTRL_CMD_GPU_EXEC_REG_OPS` exists; its constraints and Turing GSP behavior are audited below. The generic OBJFUSE writer reaches other addresses in the primary fuse window, but no stock indexed record targets the TPC fuse words `0x21C38 + 4*gpc`; `GET_TPC_RECONFIG_MASK` remains read-only. The missing evidence is an accepted write to those words and proof that it changes the physical TPC mask.

The GPU-interface alias `NV2080_CTRL_CMD_GPU_GET_TPC_RECONFIG_MASK` (`0x208001e7`) is also `DEBUG`/`DEVELOP`-only. Its host implementation forwards the GPC index to `NV2080_CTRL_CMD_GR_GET_TPC_RECONFIG_MASK` (`0x2080123b`) and copies the same output mask back; it adds no separate hardware read path.

### FECS and GPCCS firmware audit

The local TU102 610.43.03 FECS and GPCCS instruction dumps contain no literal `0x21C38`, `0x21804`, `0x21814`, or GA100 `0x820A40`/`0x820C38` access. Their direct fuse-window writes target `0x21200`, `0x21300`, `0x21700`, and `0x21800`; the GPCCS dump also has indexed I/O paths. The local privilege-map capture marks `0x21804` and `0x21814` unknown (`1` and `0` readbacks); the apparent PLM role of `0x21804` is unproved. These dumps do not reveal a TU102 TPC override or its gate.

### GPCCS per-GPC register candidate

Helper `0x2A1` builds a command from `r10 & 0x03FFFFFC`, start bit 31, `2 + (r13 != 0)` in bits 29-30, `r14&1` in bit 26, and `r12&1` in bit 0. It sends the caller's `r11` through I/O `0x1CC00`, submits the command through `0x1CA00`, and polls busy bit 31. The nonzero-`r13` path also checks completion/status and may call recovery method `0x272`. Wrapper `0x337` sets `r14=1`; `0x32F` clears it. Comparison with the separate `0x26A`/`0x201` read helper suggests `r14=1` is a data-write mode, but the command bit names and any link to TPC enable remain unproved.

### Read/write-mode inference for the GPCCS command port

The separate helper `0x26A`/`0x201` path is a read path: it submits a request through `0x1CA00` and returns data from `0x1CB00`. Helper `0x2A1` instead sends its `r11` value through `0x1CC00`, then submits the command through `0x1CA00`; wrapper `0x337` sets bit 26 through `r14=1`. This difference strongly suggests that the `0x337` path is a register-data write, though the command-bit names remain unknown. GPCCS mailbox selectors `0x13` and `0x1E` use this wrapper with per-GPC data targeting `0x409418`; selector `0x1E` data carries the `I/O[0x20500] & 0x3F` field in bits 16-21. This is the closest physical TPC-topology write candidate found, but neither `0x409418` nor its field has a confirmed role in SM activation. The local envytools `rnndb` also has no entry for these GPCCS ports or this target.

The exact TU102 GPCCS dump has a topology-shaped path at IMEM `0x1A04`. It saves input `r10`, writes `0x3F` to `0x501D20 + (gpc << 15)`, writes saved `r10` unchanged to `0x501D9C + (gpc << 15)`, then writes `0xFFFFFFFF` to `0x501D98 + (gpc << 15)`. The two stock callsites (`0x1AD4`, `0x1E78`) clear `r10` immediately before calling, so both pass zero. Other paths submit `0x3F` to `0x501D20` with both `r13=0` (method `0x66E`, after `0xF66`) and `r13=1` (methods `0x1A04` and `0x2B48`); method `0x2A2B` submits `0x80000000` with `r13=1`. Method `0x66E` also writes per-GPC setup records at `0x504520/0x504588/0x50458C/0x504590` before its `0x501D20` request. Thus `r13` is not a simple read/write selector: it changes command bits and the completion path, but its operation meaning is unknown. The six low bits and per-GPC stride make `0x501D20` a TPC-mask candidate, but stock firmware already submits `0x3F`; the register names and effect of `0x501D9C` remain unproved.

The `0x2A2B` handler has two static callers (`0x2B8C`, `0x2BAC`) through blocks `0x2B7E` and `0x2B9E`, which pass `r12=2` and `r12=1`; the handler copies incoming `r11` to `r1`. At `0x2A47`, it computes `r9 = r1 & 1`; the ordinary `bra e` at `0x2A4A` skips the `0x80000000` write when that bit is zero. If the bit is set, it sends `0x80000000` to `0x501D20 + (gpc << 15)`. Both paths join at `0x2B2F`, then the code sends constant `0x3F` at `0x2B48`. The compare branch at `0x2A8B` selects intermediate setup flow; its FUC5P encoding is marked unverified by Envytools, but both static arms reach the common tail. The meaning of incoming `r11` and of the register writes remains unknown.

The `0x66E` selector-2 path writes table-derived setup values to `0x504520`, `0x504588`, `0x50458C`, and `0x504590`, then sends constant `0x3F` to `0x501D20` with `r13=0`. Static callers pass `r10=2` to this path. A separate caller passes `r10=4`; that path appears to update table records but does not reach the `0x501D20` write. The selector branch encoding is in the unverified FUC5P family. No dynamically derived TPC mask was found.

The corresponding TU116 GPCCS instruction sequences are identical in the local dump. This points to ordinary Turing initialization shared across cards, not a CMP50HX-specific override.

The GPCCS subdispatcher routes command `0x13` to method `0x640`, which reads I/O `0x20500` into DMEM `+0xA5C`; command `0x26` routes to method `0x5E4`, which reads the same I/O into `+0xA68`. Command `0x1E` calls method `0x55E`: it puts `D[0xA68] & 0x3F` in bits 16–21 and combines those bits with `r11 & 0x1FF` to make `D[0xA64]`. Method `0xDF4` writes that record to `0x501D78 + (gpc << 15)`. The record's high field therefore comes from GPCCS I/O `0x20500`; this does not prove that this address maps to host BAR0 `0x20500`, equals the OBJFUSE active-TPC mask, or enables a TPC. The later read-only BAR0 comparison is below.

Closer dataflow confirms that `0xDF4` writes zero to `0x501D44 + (gpc << 15)` because its readiness helper clears `r0`, and sends the saved `r11` input to `0x501D78 + (gpc << 15)`. The `r11` value comes from `D[0xA64]`; the helper preserves that saved record. This is the clearest software path found that carries a six-bit field from GPCCS I/O `0x20500` into a per-GPC register. It is a stronger topology candidate than the constant `0x3F` writes to `0x501D20`, but the meaning and hardware effect of both `0x501D44` and `0x501D78` are still unknown, and the GPCCS image has no readback of `0x501D78`. It is not yet a patch point with a known SM-unlock effect.

The parent repository's read-only collector at `../tools/cmp50/bar0_read.py` includes host BAR0 candidates `0x18200`, `0x18600`, `0x1C900`, and `0x20500`, possible GPC-window aliases `0x520500 + (gpc << 15)`, fuse words `0x21C38..0x21C4C`, and per-GPC numeric offsets for `0x501D20/44/78/98/9C`. Their mappings, read behavior, and field roles were unverified before the later baseline read-only snapshot below.

An audit of 24 older local BAR0 and privilege-map JSON captures found no reads of `0x18200`, `0x18600`, `0x1C900`, `0x20500`, aliases `0x520500..0x548500`, fuse words `0x21C38..0x21C4C`, or GPCCS candidates `0x501D20`, `0x501D44`, `0x501D78`, `0x501D98`, and `0x501D9C`. The archived 2026-08-13 BAR0 snapshot has only 27 register reads and omits these offsets; the current comparison is recorded below.

`0x501D9C + (gpc << 15)` remains unresolved. GPCCS method `0x1A04` saves input `r10`, writes `0x3F` to `0x501D20 + (gpc << 15)`, writes saved `r10` unchanged to `0x501D9C + (gpc << 15)`, then writes `0xFFFFFFFF` to `0x501D98 + (gpc << 15)`. It uses the GPCCS I/O helper `0x2A1` through wrapper `0x337`. Both stock callsites (`0x1AD4` and `0x1E78`) clear `r10` immediately before the call, so stock firmware passes zero. This does not establish that `0x501D9C` is a TPC reconfiguration mask. The separate `NV0090` TSG partition-mode enum has values 0, 1, and 2, which makes a mode-like input plausible, but no data flow ties that API to method `0x1A04`. The host BAR0 readback `0x000F0000` also does not match the input value zero; the address-space mapping or read semantics remain unknown. `0x501D98=0xFFFFFFFF` may be a validity or permission field, but its role is unknown.

A no-ignore search across local project source and register-map file types found the `0x501Dxx` constants only in the TU102 and TU116 GPCCS disassemblies, this findings note, and the read-only collector. No additional local definition or named register map surfaced.

### GPCCS queue and topology-record dataflow

The read-only report now emits a per-GPC comparison of the fuse-derived active mask, low six bits from direct BAR0 `0x20500`, each possible window alias, and bits 16–21 of the `0x501D78` record. It labels the latter three values as candidates and does not treat a match as proof of an activation control.

Mailbox selector `0x1A` routes to method `0x1C77`; it does not call the similarly numbered `0x1A04` register initializer. Method `0x1C77` uses DMEM `0xAA4` and `0xAA8/0xAAC` to build per-GPC context data, then queries `0x5001F4 + (gpc << 15)` through helper `0x26A`; helper `0x201` returns the read response from I/O `0x1CB00`. No path from this selector to the `0x501D9C` candidate was found.

After writing the base-shaped value to `I/O[0x1C900]`, routine `0xF66` calls helper `0x26A` for register IDs `0xC30`, `0xC34`, `0xC38`, and `0xC3C`. Helper `0x201` submits each request through I/O `0x1CA00`, polls completion, and returns data from `0x1CB00`. `0xF66` counts nonzero responses in DMEM `0xAAC` and records their four positions in `0xAB0`; later methods use those fields, but the IDs' meanings remain unknown. This ties `0x1C900` to the register-command setup, but does not prove that direct `IORD I[0x20500]` reads use the selected base. The `0x520500 + (gpc << 15)` aliases remain capture candidates only.

An immediate search in the GSP IDB found no references to the relative IDs `0xC30..0xC3C`, the GPCCS write target `0x409418`, or the `0x501D78` field. The observed write path therefore remains inside GPCCS firmware; no host-RM or GSP-side setter has been identified.

The mailbox also routes selector `0x17` to method `0x612` and selector `0x26` to `0x5E4`. Both repeat the `I/O[0x20500]` read into DMEM `0xA68`, while storing their payloads at `0xA6C` and `0xA78`. This makes `0x20500` shared topology metadata across three GPCCS methods; only method `0x55E` is shown consuming its low six bits in the `0x501D78` record.

The main startup path calls IMEM `0xF66` at `0x3068` before entering the mailbox loop that dispatches queued methods at `0x2BBE`. Thus the `0x1C900` base write precedes a selector `0x13` read of `I/O[0x20500]` in this path. Whether that base redirects the read remains unknown.

Further tracing of IMEM `0xF66` shows it writes `0x500000 + (DMEM[0xAA4] << 15)` to GPCCS I/O port `0x1C900` through helper `0x1D8`. This value has the shape of a GPC base and may select a GPC I/O window, but `0x1C900` is unnamed locally. The GPCCS read of `I/O[0x20500]` may therefore use a selected view rather than map directly to host BAR0 `0x20500`. The collector now also includes `0x1C900` and possible BAR0 aliases `0x520500 + (gpc << 15)`; all mappings remain hypotheses. The 24 archived BAR0/privilege JSON captures contain none of these addresses.

IDA's immediate search in the GSP RM image found no direct references to `0x1C900`, `0x500000`, `0x520500`, or `0x20500`. This leaves the observed base write inside GPCCS; indirect GSP writes are not ruled out.

The exact TU102/TU116 disassembly comparison finds `0x1C900` and the three `0x20500` reads only in GPCCS; the matching FECS images contain none. This base selection and topology input are GPCCS-specific firmware paths shared by those Turing samples.

The same initialization routine reads `I/O[0x18200] & 0x1F` into DMEM `0xAA8`; later setup code uses that field alongside the GPC index at `0xAA4`, but its role is unknown. The parent read-only collector now includes host BAR0 candidate `0x18200`; an audit of the 24 saved register JSONs found no read at that offset either.

The dispatcher at IMEM `0x2BBE` drains entries from a DMEM command ring at `0xAB4`; each entry supplies a selector in `r10` and a payload in `r11`. It normalizes the selector with `0xFFFF0FFF`. Selector `0x13` calls method `0x640`, which saves the payload at DMEM `0xA5C`, reads GPCCS I/O address `0x20500`, and caches that word at `0xA68`. Selector `0x1E` calls method `0x55E`, which saves its payload at `0xA60` and builds `0xA64 = (payload & 0x1FF) | ((DMEM[0xA68] & 0x3F) << 16)`. The exact FUC6 disassembly shows both methods then set `r11 = 1 << gpcId` and send it through helper `0x337` to target `0x409418`. This payload is a one-hot GPC selector, not a TPC mask; the target's further effect is unknown.

The exact TU102 FECS and GPCCS images both poll Falcon I/O `0x200` bit 2, read the selector from I/O `0x1A00` and payload from `0x1900`, then acknowledge through I/O `0x1D00`. FECS routine `0x29B` forwards the pair into its DMEM queue; GPCCS routine `0x9BF` queues selectors such as `0x13` and `0x1E` at `0xAB4` for the dispatcher above. FECS writers build the selector payloads from its DMEM fields, including records at `0x1078/0x107C` and `0xE00`; no source path from the raw OBJFUSE words into these mailbox payloads was found. These are Falcon mailbox selector values, not public NV2080 control IDs. The path is ordinary firmware command handling; it still does not show that the `0x501D78` record reconfigures TPCs.

Selector `0x1E` cannot pass the six TPC bits in its payload: method `0x55E` masks the payload to `0x1FF`, while bits 16–21 of `0xA64` come only from `I/O[0x20500] & 0x3F`. The separate `0x501D9C` write is not selected by this mailbox dispatch; its two direct callers of method `0x1A04` both pass zero. No normal mailbox selector found here supplies a nonzero `0x501D9C` value.

Two later setup paths load `0xA5C` and `0xA64`, call method `0xD21`, then call `0xDF4`. Method `0xDF4` writes those values to `0x501D44 + (gpc << 15)` and `0x501D78 + (gpc << 15)`, using DMEM `0xAA4` as the per-GPC index. This confirms that the low six bits read from GPCCS I/O `0x20500` reach bits 16–21 of a per-GPC topology-shaped record at `0x501D78`. It does not establish that this field is the active or reconfiguration TPC mask, or that changing it enables spare TPCs. No direct link from this dataflow to the separate `0x501D9C` candidate was found. The local published Turing/GV100 headers searched here do not name `0x409418` or the `0x501Dxx` fields. The matching numeric host BAR0 offset `0x20500` remains a hypothesis until the GPCCS I/O mapping is confirmed.

GPCCS initializes DMEM `0xAA4` at IMEM `0xF66` from `I/O[0x18600] & 0x1F`. `DF4` then uses this field for both the `0x8000` register stride and a one-hot bit index. The same instruction sequence exists in the TU116 GPCCS image. This supports identifying `0xAA4` as the current GPC index, but no local register map names I/O address `0x18600`.

### GPCCS microcode delivery path

`kgraphicsAcquireNetlistImages_inferred` (`0x5231904`) acquires BINDATA images into `GraphicsManager+0xC00`; `g_bindataGrNetlist_TU102_inferred` (`0x4BF4408`) is the TU102 source. `bindataStorageAcquireData` (`0x4C0DD3C`) allocates and inflates this source when its compression flag is set. The parser `kgraphicsParseNetlistImage_inferred` (`0x5258CF0`) selects GPCCS IMEM region `0x40` and DMEM region `0x3F`, then points `pGpccs->paImemWords` and `paDmemWords` into the acquired image buffer. The exact production IMEM region is 12,584 bytes (SHA-256 `f8a57f19da68a98131dcb736d66ceae7cd145e1de214427866b8036a7b713c4b`); DMEM is 2,896 bytes (SHA-256 `11a54e23a2443b236e0bc38384792cd5a7ef2902c8c8bdfac33fce31cfc21dbf`). `gpccsLoadCtxswUcode_TU102_regF1xx_inferred` (`0x524AA60`) uploads those arrays through Falcon IMEM/DMEM ports (`0xF180/0xF184/0xF188` and `0xF1C0/0xF1C4`) and computes word sums.

The GPCCS code therefore lives in a GSP-side netlist buffer and is uploaded by GSP. TU102 `g_bindataGrNetlist` storage at `0x4BF4408` points to compressed bytes at `0x4A94D58` inside the GSP RM image data segment (`actualSize=0x1ECC8`, `compressedSize=0xBCC2`, flags `0x9`). `kgraphicsGetNetlistImage_TU102_inferred` returns this static storage directly and sets its consumed flag; no external archive lookup appears in this getter. The host extracts the GSP image and its signature as separate sections, then supplies that signature to Booter; changing these embedded netlist bytes changes the signed image. The optional `ucodes_tu10x.bin` load is gated by `GR3428ReadUcodesBin`; the local 610.43.03 file contains only a header and zero data and does not override this static netlist storage. The public `gpccs_inst.bin` is a different build and size. No supported GPCCS patch path is established.

The existing `02-cmp50-rt-core-count.patch` only changes `NV2080_CTRL_GR_INFO_INDEX_RT_CORE_COUNT` to `56` for the supported CMP50HX PCI IDs. It does not change a TPC mask, the active-SM count, or GPCCS code; it opens an RT capability report path and is not an SM unlock.

### EFI compute unlock versus physical SM count

The local EFI A/B report's “unlock” is a FECS issue-rate change. Its documented write set is FECS PLM `0x409650`, SS0 `0x409664`, and SS1 `0x40966C`; the GSP callback at `0x528F508` writes register-map IDs `0x9664` and `0x966C`. The stock-driver A/B reports FP32 and DP4A throughput gains, but records no SM/TPC count or per-GPC mask. It proves full-speed compute on the existing topology, not 16 additional SMs.

This gives a proven pre-OS route for FECS speed registers. It does not establish permission to write GPCCS/PGRAPH topology fields: the FECS PLM and SS0/SS1 controls are separate from the unknown `0x501Dxx` candidates.

### ECC TPC-repair status API

The local 610.43.03 SDK has `NV2080_CTRL_CMD_ECC_GET_REPAIR_STATUS` (`0x20803404`). Its payload contains only output booleans for “TPC repair pending” and “channel repair pending”; it is a status query, not a repair or TPC-enable command. No ECC TPC-repair setter was found in the local SDK or host RM sources, so this does not expose a route to add SMs.

### VBIOS script path check

The saved CMP50HX/RTX 2080 Ti VBIOS comparison contains no parsed script reference to the GPCCS candidates or a TPC reconfiguration mask; its 41 parsed GR operations are identical and it found no VBIOS RT-enable write. The parser warns about packed Turing tables, so this rules out only the visible parsed-script path, not every VBIOS or fuse mechanism.

### TPC partition-mode control audit

The 610.43.03 SDK documents `NV0090_CTRL_CMD_SET_TPC_PARTITION_MODE` (`0x900101`) as a mode for a TSG/context. Its parameters are only `mode` and `bEnableAllTpcs`; the lower `NV0080`/`NV2080` structure also carries `hChannelGroup` and `grRouteInfo`, but no TPC mask. `kgrctxCtrlSetTpcPartitionMode_IMPL` forwards the request to Physical RM (or the internal `0x900102` control); it does not write a topology register. The corresponding `NV2080_CTRL_CMD_GR_SET_TPC_PARTITION_MODE` (`0x2080122C`) is a separate device control using the same context-oriented structure.

The exposed `GET_TPC_MASK` implementation returns `pKernelGraphicsStaticInfo->floorsweepingMasks.tpcMask[gpcId]`; its legacy path returns the copied floor-sweep cache. This mask comes from the GSP/OBJFUSE path mapped above. The public sources expose the partition API wrapper and vGPU RPC serialization, but not a Turing handler that changes the physical mask. The evidence supports treating `bEnableAllTpcs` as a context-level choice among the RM's current TPC topology; it does not show a way to override fused-off TPCs. This API is not a supported 16-SM unlock path.

Local references: `open-gpu-kernel-modules/src/common/sdk/nvidia/inc/ctrl/ctrl0090.h`, `ctrl/ctrl0080/ctrl0080gr.h`, `src/nvidia/src/kernel/gpu/gr/kernel_graphics_context.c`, `kernel_graphics.c`, and `kernel_graphics_manager.c`. No hardware action was taken. The open question remains the GPCCS `0x501Dxx` register space: confirm its mapping and the meaning/privilege of the per-GPC fields before proposing a firmware change.

### Generic GPU register-operation control

The 610.43.03 SDK also defines `NV2080_CTRL_CMD_GPU_EXEC_REG_OPS` (`0x20800122`). A `GLOBAL` operation is a privileged BAR0 read or write; its header requires a legal, supported offset. `gpuValidateRegOffset_IMPL` checks the BAR0 bound and checks the user-register allowlist for non-admin callers. An OS administrator skips that allowlist check, but this is not the final operation check: the source says another `gpuValidateRegOp` validation follows, and its implementation is not in this open source tree.

The GSP IDB has a row for `0x20800122` with the expected `0x30` parameter size, but its entry at `0x51D8844` only calls `rmCtrlGrGetClassList` and copies class-list output; it does not visibly process regOps. The open TU10X HAL binds `rpcGpuExecRegOps_STUB`, whose body returns `NV_VGPU_MSG_RESULT_RPC_UNKNOWN_FUNCTION`; the normal GSP RPC path therefore cannot service this register-operation request on this build. The plugin-only `NV2080_CTRL_CMD_GPU_EXEC_REG_OPS_NOPTRS` (`0x2080019D`) has a GSP row at `0x405DED8`, but its entry at `0x51DEF3C` fetches HSHUB mux records through internal control `0x20800A42`; it does not visibly parse regOps or write a register.

The separate SM-debugger control `NV83DE_CTRL_CMD_DEBUG_EXEC_REG_OPS` (`0x83DE031D`) has a GSP row at `0x40538C0`. Its entry at `0x59A20F4` forwards only a four-byte internal control `0x83DE0410`; that handler at `0x52F1038` returns one Boolean. The open host wrapper validates the operation offsets, then forwards the full parameter block to physical RM, but the loaded GSP entry does not show execution of the regOp array. These table/body differences leave the public, plugin-only, and debugger regOp paths unproven as global register writers on TU102.

The diagnostic `NV208F_CTRL_CMD_GR_INJECT_CTXSW_UCODE_ERROR` (`0x208F1206`) is not a code-upload control. Its 12-byte payload contains only an error type, error method, and `bInjectGpccs` flag; that flag selects whether the simulated context-switch error targets GPCCS or FECS. It accepts no ucode image or instruction buffer.

The internal access-map control `0x20800A41` also has a GSP row (`0x405EF78`, size `0x500C`, entry `0x544317C`). The entry reads fields and calls HSHUB methods, but no writes to the output map are visible. The host builder zero-initializes the block and treats `userRegisterAccessMapSize == 0` as unsupported, so the TU102 per-offset allowlist is still unknown. No regOp was issued. No API evidence here proves access to `0x21C38` or `0x501Dxx`.

### Subcontext TPC partition-table control

The SDK also has `NV9067_CTRL_CMD_SET_TPC_PARTITION_TABLE` (`0x90670102`). Its 0x402-byte payload sets a per-subcontext list of global logical IDs for TPCs already described as enabled. The GSP table row at `0x404CAD0` points to `0x512C8D4`; that handler resolves `KernelCtxShareApi` subcontext state and shows no OBJFUSE or global topology write. This is a context assignment API, not evidence that the physical TPC mask can grow.

A broader local header search found no named TU102/Turing TPC reconfiguration register or physical mask setter. Searches for `RECONFIG_PLM`, `RECONFIG_OVR`, `0x501Dxx`, and the candidate low offsets `0x1D20/44/78/98/9C/BC` found no register definition. Its only extra TPC/GPC “power-gating mask” hit was for Tegra iGPU; do not apply that field to TU102. The remaining unnamed candidates are the GPCCS `0x501Dxx` fields and their selected I/O view.

### GSP floorsweep-mask response chain

The host `kgraphicsLoadStaticInfo_KERNEL` requests `NV2080_CTRL_CMD_INTERNAL_STATIC_KGR_GET_FLOORSWEEPING_MASKS` (`0x20800A26`), then copies the selected GR record into `KernelGraphicsStaticInfo`. The public `GET_TPC_MASK` path reads this cache. This is a report path from GSP to host state; changing this result alone is not evidence that a disabled TPC can run.

The GSP control row at `0x405EC18` binds `0x20800A26` to `nv2080CtrlInternalStaticKgrGetFloorsweepingMasks_handler` at `0x5233AB0`. The handler fills the output record through GraphicsManager callbacks. On TU102, its callback at `GraphicsManager+0x128` resolves to `graphicsManagerGetActiveTpcMask_TU102_inferred` (`0x52F4A00`), which reads OBJFUSE relative `0xC38 + 4*gpc` (BAR0 `0x21C38 + 4*gpc`) and returns `(~rawFuseWord) & ((1 << numTpcs) - 1)`. The handler writes its response buffer; it does not write a TPC configuration register.

The open host call chain places this query in `kgraphicsLoadStaticInfo_KERNEL`, which is called by `kgraphicsStatePostLoad_IMPL`. It copies the returned masks into the host `KernelGraphicsStaticInfo` cache after the state-load step. A change to this response alone would alter reported/cached topology; it is not evidence that physical TPCs were enabled during initial GR setup.

### Reconfiguration-mask control is not a physical TPC setter

The GSP row for `NV2080_CTRL_CMD_GR_GET_TPC_RECONFIG_MASK` (`0x2080123B`) binds to `nv2080CtrlGrGetTpcReconfigMask_handler` at `0x52DE954`. That function reads a key/value table at `pKgrStaticQueryCache + 0x2990`; static-cache population links this table to the SM issue-rate-modifier V2 query (`0x20800B03`). It copies table data to the caller and contains no GPU register write. The control name therefore does not establish a way to change the `0x501D9C` candidate.

### Remaining OBJFUSE access-table gap

`nvocInstantiateClassById_inferred` (`0x51E613C`) is a generic NVOC class factory. It finds the class record at owner `+0xAE8`, creates the class object, and calls its `vtable[6]` initialization hook. The OBJFUSE constructor clears `0x360` bytes; its generated function-table setup does not populate the six runtime access-table fields at `+0x324/+0x328/+0x330/+0x340/+0x348/+0x350`. Targeted instruction scans around the OBJFUSE methods, class factory, constructor, and generated setup found no direct stores to those fields. The access helpers need non-null key arrays, descriptor arrays, and counts, so their TU102 initialization path is still missing from this trace; this bounded scan does not prove that no later or indirect initializer exists.

The `+0x130` range gate calls an opaque OBJGPU callback to get its base, then accepts offsets from `base` through `base+0x6000` except the dword at descriptor `+0x7C`. It asks the runtime table for key `(accessSize=0, flags=0)`. From existing fuse mappings, `base=0x21000` is only an inference; the selected descriptor's `+0x7C` value is unknown. Thus static analysis still cannot prove whether relative `0xC38` passes this gate or can be written.

### Fuse-override-list writer is outside the TPC-mask window

The method at `0x5306CCC`, previously named `graphicsManagerApplyFuseOverrideList_variant10_inferred`, is now `graphicsManagerApplyTpcDisableOverrides_GA100_inferred`. Exact-ELF HAL tracing selects it for GA100 NVOC index 42 and a no-op for TU102 index 37. A low-five-bit selector value of 10 is insufficient to identify the architecture. Its input list goes through a GPC-domain mapping method; mapped indices are bounded to 63. The old "fuse IDs" interpretation was not supported and the list parameter is now `pGpcIdList`. It writes relative offsets `4*(index+526)`, from `0x838` through `0x934`, distinct from raw status `0xC38..0xCB7`. It rebuilds a disable mask against the available pool `active | old_override`; the shadow-bank role and gate still need direct TU102 proof.

The remaining plausible physical path is still the GPCCS per-GPC `0x501Dxx` sequence. Its role and host BAR0/I/O mapping are not known; the normal callers found for the `0x501D9C` write pass zero, and the `0x501D20`/`0x501D78` writes do not yet prove TPC activation. The next useful proof is a read-only capture that compares the fuse-derived per-GPC mask with the GPCCS `0x20500` input and `0x501D78` fields after their mapping is established. No hardware read or write was made in this pass.

### TU102 fuse-aperture write candidate

`gpuWriteRegViaAperture_inferred` (`0x5184E3C`) contains a direct BAR0 write path. The TU10x policy callback returns “not blocked” for relative offsets `0xC38..0xCB7`, and the TU102 resolver maps `0xC38 + 4*gpc` to BAR0 `0x21C38 + 4*gpc`. If an access descriptor is present, the helper calls its owner at `+0x40`; with no descriptor, it stores through `pGpu->pBar0Mapping`. The lookup's null-table error path executes `_ebreak`, so reaching this fallback is not proven.

The additional pointer used by the writer is at `OBJGPU+0x1DB8`; it is the `Jtag` object (class ID `0xD73CF9`), not a generic register-access object. The corrected TU102 HAL-index result and its bit-3 requirement are detailed below in “TU102 JTAG check in the fuse writer.”

`applyIndexedFirmwareRegFields_TU102_inferred` can read a `1b3d` firmware record, merge selected bits, and issue a write when its third argument is `1`. All six direct callers found in this GSP pass third and fourth arguments as `0`, so they only read indexed values. The saved CMP50HX and RTX 2080 Ti ROM tables also contain no records for `0x21C38..0x21C4C`. Thus the existing firmware path does not issue a TPC-mask write.

A future code-level experiment would need a TU102 pre-GR write path that bypasses the OBJFUSE lookup, which may trap when its runtime tables are absent, and writes `0xC38 + 4*gpc` through the BAR0 mapping. The existing policy allows that offset range, while the active Jtag gate requires BAR0 `0x1373A0` bit 3 to be 1. Clearing raw fuse bits would change the GSP getter's reported mask, but neither hardware acceptance nor physical SM activation is proved. The `1b3d` RMW helper is not currently used for writes: all six callers use read mode. The nearby callback at `0x52ABE9C` writes `0x381C/0x3820`, but the TU102 HAL does not select it. TU102 selects `graphicsWriteSmSpeedSelectOverridesViaRegMap_inferred` at `0x528F508`, which passes only register-map IDs `0x9664` and `0x966C`; this is not a TPC fuse-write hook.

### TU102 JTAG check in the fuse writer

The GSP class map ties `OBJGPU+0x1DB8` to `Jtag` class ID `0xD73CF9`; `OBJGPU+0x1DC0` is `OBJFUSE` class ID `0x95BA71`. The IDB's old `pRegisterAccess` field label at `+0x1DB8` was wrong. The Jtag constructor reads `ChipHal.__nvoc_HalVarIdx` at `GpuHalspecOwner+0x10`. The generated HAL map assigns TU102 (arch `0x16`, impl `2`) index `37`; for this index the Jtag constructor installs `sub_5213990` at object `+0x100` and sets its enable byte at `+0x108` to `1`. The callback returns the inverse of BAR0 `0x1373A0` bit 3, and the writer blocks when the result is nonzero. Therefore this TU102 write path requires bit 3 to be `1`. A read-only BAR0 capture on boot `9b3c1d04-e640-498d-bffb-b5bf3fbb08f2` read `0x0000000A` on both BDF `03:00.0` and `04:00.0`, so the JTAG gate passes on those cards in that boot. This does not resolve the OBJFUSE access-descriptor lookup or provide a stock write-mode caller for `0xC38`; no write was issued.

### Host kernel direct BAR0 write candidate

The internal `GPU_REG_WR32` macro calls `regWrite032`, which reaches `_regWriteUnicast` and then `osDevWriteReg032`. The generated HAL binds the `0x2FFFF` guest-range guard only for the VF RM variant; physical TU102 selects `gpuSanityCheckVirtRegAccess_ac1694`, which returns `NV_OK`. `DEVICE_INDEX_GPU` maps a discrete GPU to BAR0. Thus a physical host write to `0x21C38 + 4*gpc` or `0x501D9C + (gpc << 15)` is software-reachable after reset, attachment, and power checks. It bypasses GSP Jtag and OBJFUSE lookup gates, but hardware acceptance remains unknown. `gpuHandleWriteRegisterFilter` is empty in this source.

`gpuPostConstruct_IMPL` constructs `pGpu->registerAccess` before child engine objects. GSP-RM boot occurs later in `_kgspBootGspRm`. This is a plausible early hook for a write to the OBJFUSE shadow at `0x21C38 + 4*gpc`, which GSP reads later; the fuse shadow may ignore the write. An early write to `0x501D9C + (gpc << 15)` may be overwritten after GSP starts, because GPCCS method `0x1A04` writes that field and both stock callers pass zero. No later host hook before GR setup has been identified. Neither write is a verified physical unlock.

### SM count per TPC from GSP GR_INFO

The internal GSP control row for `NV2080_CTRL_CMD_INTERNAL_STATIC_KGR_GET_INFO` (`0x20800A2A`) reaches handler `nv2080CtrlInternalStaticKgrGetInfo_TU102_inferred` (`0x522E7A4`). Its helper maps info index `0x20`, `NV0080_CTRL_GR_INFO_INDEX_LITTER_NUM_SM_PER_TPC`, to `2` when `OBJGPU+0x678` is clear. I traced both setters in `gpuConfigureNetlistSelectionAndSmInfoMode_inferred` (`0x51EDAEC`): one is gated by a nonzero `osReadRegistryDword(..., "RMForceNetlistNumber", ...)` status and a nonzero callback at `OBJGPU+0x1C0`; the other is in the zero-status branch and runs when `OBJGPU+0x4EB8` is clear. The set flag selects a VMIoPD GRSM-info path, whose helper (`graphicsReadVmiopdSmPerTpc_inferred`, `0x52BC948`) can return `1` or `2`. The CMP50HX runtime flag and that path's result are still unknown. This is an SM-per-TPC information path, not a TPC-mask write. A 16-SM increase therefore requires eight additional usable TPCs only if the active path reports two SMs per TPC. The active fuse mask has six bits per GPC, and the safe TPCs to select remain unknown without the per-GPC hardware mask.

Five saved local BAR0 JSON captures were parsed; none records the OBJFUSE words at `0x21C38..0x21C4C`, so those offline snapshots do not fill the per-GPC mask gap.

A local search of published TU102 headers found no named TPC reconfiguration or override register matching the GA100 lead. The open kernel source search found no direct Turing write to that control; its TPC reconfiguration API is a debug/develop query, and the GSP handler reads cached data. This is limited negative evidence because private register definitions may not be in the published headers. No confirmed TU102 activation register is identified yet; GPCCS per-GPC offset `0x501D9C` remains an unnamed candidate because both stock calls pass zero and no readback ties it to active TPCs.

### OBJFUSE access-table initializer search

A decoded-operand scan of the full GSP RM text looked for direct `sw`/`sd` stores to OBJFUSE fields `+0x324/+0x328/+0x330/+0x340/+0x348/+0x350` when the base register was loaded from `OBJGPU+0x1DC0`. It found no such store. This agrees with the OBJFUSE constructor and generated init function, but does not rule out table pointers copied from another object or an indirect initializer. The `gpuWriteRegViaAperture` call to `objfuseLookupAccessSizeFlagsContext` still reaches an `_ebreak` path if the required runtime table is absent; the actual TU102 table state is not available in the static IDB.

`gpuWriteRegViaAperture` does not check the lookup's return code. If the tables are absent, the lookup logs an error, executes `_ebreak`, and returns. The GSP trap dispatcher routes non-ECALL causes through a resident handler table, but I have not traced that table's runtime setup or shown that execution resumes at the direct BAR0 store. The descriptor-free store fallback is therefore not proven reachable.

An offset-only scan produced matches because other GSP structures reuse these numeric fields. For example, `sub_51909F8` manages `BINDATA_STORAGE` records and their buffers; its matching stores are not based on the OBJFUSE pointer. HAL table builders also use overlapping offsets. The pFuse-base-tracking scan found no direct table-field stores; indirect copies remain possible.

### Review of the stockflow write paths (2026-10-07)

`patches/cmp50hx/01-cmp50-stockflow.patch` contains two separate write paths. Its host-side `GPU_REG_WR32` path writes and reads back PCIe policy registers. This confirms a usable physical BAR0 write call in the host driver, but the patch does not use it for OBJFUSE words at `0x21C38 + 4*gpc` or GPCCS offsets in `0x501Dxx`.

For protected FECS state, the patch stages Falcon instructions in the GSP-RM boot signature buffer. The boot code uses a BAR0 writer to touch FECS PLM `0x00409650` and SM speed override fields `0x00409664`/`0x0040966C`, with values `0x88888888`/`0x8`; the patch labels these as full-speed SS0/SS1. This is a targeted boot-time writer, not evidence that those fields enable fused TPCs. `kflcnRegWrite_HAL` in the patch handles SEC2 Falcon DMEM/IMEM setup and diagnostics; it is not the TPC-mask writer.

The patch contains no writes to the active-mask fuse words or the GPCCS `0x501Dxx` candidates. Published TU102 headers also have no definitions for these offsets. The GPCCS routine at IMEM `0x1A04` writes `0x3F` to `0x501D20 + (gpc << 15)`, its input value to `0x501D9C + (gpc << 15)`, then `0xFFFFFFFF` to `0x501D98 + (gpc << 15)`. Both stock callers clear the input before calling it. Other GPCCS paths write `0x80000000` to `0x501D20`, so its `0x3F` value alone is not enough to call it an active-TPC mask. The meaning of `0x501D9C` and a value that enables extra TPCs remain unproved.

The GPCCS dump gives a second, narrower mask-source candidate. Its setup reads a GPC index from I/O `0x18600`, forms `(0xA0 + gpc) << 15` = `0x500000 + (gpc << 15)`, and writes that as the I/O base at `0x1C900`. Later methods read I/O `0x20500`; the low six bits are packed into bits 16-21 of the per-GPC record at `0x501D78 + (gpc << 15)`. A direct BAR0 alias at `0x520500 + (gpc << 15)` was inferred from this setup, but the read-only capture below shows that alias does not reproduce the fuse masks and is mostly an unmapped-target response. Treat the GPCCS I/O source as a separate address space until its host mapping is proved.

The read-only collector at `../tools/cmp50/bar0_read.py` was run on both cards on 2026-10-07. GSP’s active mask is `(~rawFuse) & 0x3F`:

| BDF | Raw fuse words, GPC0-GPC5 | Active TPC masks | Active TPCs |
|---|---|---|---:|
| `0000:03:00.0` | `01, 02, 00, 00, 3F, 00` | `3E, 3D, 3F, 3F, 00, 3F` | 28 |
| `0000:04:00.0` | `3F, 01, 01, 00, 00, 00` | `00, 3E, 3E, 3F, 3F, 3F` | 28 |

Each card therefore has eight disabled TPC bits: card `03` has GPC0 bit0, GPC1 bit1, and all six GPC4 bits set in the raw disable words; card `04` has all six GPC0 bits plus GPC1 bit0 and GPC2 bit0. If the active path uses two SM per TPC, these masks account for 56 active SM and leave eight TPCs to recover for a 72-SM target.

The same capture found direct BAR0 reads of `0x18200`, `0x18600`, and `0x1C900` equal to `0xBAD00100` on both cards; direct `0x20500` reads zero. The inferred `0x520500 + (gpc << 15)` reads were `0x4044` or `0` for GPC0 and `0xBADFxxxx` for most other GPCs. `0xBADFxxxx` is the known absent-unit response in local CMP50 captures. These reads do not validate the host alias. Direct reads of `0x501D20` returned `0x3F` for GPC0-GPC4 and `0xBADF2025` for GPC5; `0x501D9C` returned `0x000F0000` for GPC0-GPC4; `0x501D78` was zero for most accessible windows. These values do not identify a writable TPC mask field.

The prior hardware evidence at `../experiments/cmp50-privilege-map/evidence-matrix.json` records writes to a different fuse shadow, BAR0 `0x21168`, ignored both from the CPU and from the signed Booter. That is not a direct test of TPC fuse words at `0x21C38`, but it shows that a reachable BAR0 write path does not guarantee fuse-shadow acceptance.

The stockflow writer is verified for FECS speed fields and selected PCIe controls; it is not a general TPC-enable method. The read-only capture gives `BAR0[0x1373A0] = 0xA` on both cards, so the GSP JTAG callback's bit-3 gate passes. Static TU10x policy also returns not-blocked for OBJFUSE-relative offsets `0xC38..0xCB7`, including the TPC-mask words. This leaves the GSP OBJFUSE writer as a concrete candidate. Its access-size/flags lookup requires runtime descriptor tables; the TU102 function table selects an unsupported metadata callback at `OBJFUSE+0x298`, and the required descriptors have not been verified. No write was attempted during this read-only pass.

Follow-up IDA tracing resolved one more gate: `objfuseRegisterRangeGate_TU102_inferred` first calls an opaque `OBJGPU+0x318` callback for a range base, then checks the `(accessSize=0, flags=0)` descriptor and accepts offsets in `[base, base+0x6000]`, except the descriptor's field at `+0x7C`. The base returned by this separate `OBJGPU+0x318` callback remains unknown. The OBJFUSE runtime type has `accessSizeFlagsCount`, `accessSizeFlagsDescriptorBase`, and `accessSizeFlagsKeyTable` at `+0x324/+0x328/+0x330`. A later HAL method at OBJFUSE `+0x270` (`objfuseInitializeAccessSizeFlagsTable_inferred`, `0x519B554`) allocates these tables in selected function-table branches and calls a separate provider at `+0x278`; at the time of this review, the TU102 branch was unresolved.

Follow-up (2026-10-08): the TU102 HalVarIdx-37 table does select the `+0x270` initializer and `+0x278` provider. The provider returns base `0x21000` and length `0x1000`; if the initializer runs, it creates a route-0 child view backed by `OBJGPU.pBar0Mapping`. The registered owner writer then reaches the ResourceTree Write32 path and can issue a store through the BAR0 mapping. The direct `+0x270` slot call found in GSP is in an unreferenced FUB helper, so normal-boot invocation and live descriptor state remain unknown. The separate `OBJGPU+0x318` range-base callback and the hardware response to a `0x21C38` write are still unresolved.

The GSP active-mask reader establishes the OBJFUSE input polarity: `activeMask = (~rawFuseWord) & validTpcMask`. If a writable override uses the same encoding, its requested raw payload would be `rawNew[gpc] = rawCurrent[gpc] & ~extraTpcBits[gpc]`. The new capture supplies `rawCurrent` for both cards, but it does not prove that these fuse words accept writes or that changing the reported mask activates physical TPCs.

### One-bit OBJFUSE host-write probe (2026-10-07)

A test-only 610.43.03 module was built from the verified source archive with the full CMP50 patch set, the shared Linux string compatibility patch, and a BDF-gated probe. During hotload, `kgspBootstrap_TU102` ran the probe four times for GPU0 (`0000:03:00.0`). Each time the host `GPU_REG_WR32` call wrote `0` to BAR0 `0x21C38` after reading `1`, but the immediate readback stayed `1`. This direct host BAR0 write did not change the raw TPC-mask word; it must not be scaled to the other disabled TPC bits.

The candidate then failed GSP initialization on both cards with `CMP50_STOCKFLOW_V551: SIGNED_EXACT_STATE_MISMATCH` and `CMP50_COMPUTE_UNLOCK_V274: POST_FWSEC_COMMIT_FAIL`. The installed modules were restored, then a cold reboot returned the host to stock operation. Both installed module hashes were unchanged; `nvidia-smi` and CUDA again saw both cards, each at 56 SM, and the raw TPC masks matched the baseline table above. The live test did not invoke the GSP OBJFUSE aperture writer, so that separate path remains untested. The next candidate must load at cold boot to avoid the hotload GSP-state mismatch.

### Signed-Booter TPC probe cold-boot result (2026-10-07)

The test-only candidate used the signed Booter BAR0 writer to target `0x21C38` with raw value `0` for BDF `0000:03:00.0`, only when the raw word was `1`. It repurposed the final `RESET_PLM=0xFF` reaffirmation: payload slot `0xBCCC` changed from `0xFF` to `0`, and `0xBCE8` changed from `RESET_PLM` to `0x21C38`; both use the existing writer gadget at PC `0x10AA`. The earlier reset-window write remained in place, and the V551 pass gate still checked the final reset-PLM readback. Candidate hashes were `nvidia.ko` `31f13cac35ea30d518d06c3117073b6bd7b02592220f93717aaa5838e94e3534` and UVM `1e4cc4686bb8662bc0098c0ced25eebae9033c151c81c7787e7ecc8517bb962b`.

The candidate ran after a full poweroff and manual power-button start (boot ID `2b55c06f-2172-41cb-9419-ce8ee455cab4`). Kernel `BDF_STATE` logs map RM GPU0 to bus 4 / BDF `0000:04:00.0`, and RM GPU1 to bus 3 / BDF `0000:03:00.0`. The probe marker appeared for both GPU labels with `raw_before=00000001`. That does not agree with the BDF `0000:04:00.0` BAR0 snapshot, whose GPC0 raw mask was `0x3f`; verify the marker's GPU context and BAR mapping before trusting the BDF gate.

The signed full-speed / stock-relock / WPR-down pass marker appeared for both GPUs. No `SIGNED_EXACT_STATE_MISMATCH`, `POST_FWSEC_COMMIT_FAIL`, RmInit failure, or Xid was logged. Post-boot BAR0 masks stayed at baseline: BDF `0000:03:00.0` `[01,02,00,00,3f,00]`, BDF `0000:04:00.0` `[3f,01,01,00,00,00]`. The CUDA driver API still reported 28 TPC / 56 SM on each card, so this signed Booter attempt did not unlock SMs.

The restore script put the original modules back on disk; a follow-up reboot loaded them. Their hashes are `nvidia.ko` `4ab5759bc3c314b92ab39267f77e837a6af81cd2fc3e3ea9ce73f7b98ad0d937` and UVM `0c23d098ff50e737b9d10e5a7af30a9cefc7d505c1fd41c08909ded8cf2924e9`. On boot ID `e33e24cc-930d-4bbe-a819-36a0b3cbff82`, both GPUs again reported 56 SM, with no Booter probe or GSP failure markers.

WoL is configured persistently on the host: `/etc/netplan/50-cloud-init.yaml` has `wakeonlan: true`, systemd generates `WakeOnLan=magic`, sysfs reports wakeup enabled, and `ethtool` reports `Wake-on: g`. A wake packet after poweroff was not re-tested in this recovery; earlier attempts did not wake the host.

### Read-only GPU/BDF context probe V2 (2026-10-07)

To resolve the earlier probe-log/BDF mismatch without changing the Booter signature or TPC registers, a logging-only `nvidia.ko` was built with marker `CMP50_TPC_CONTEXT_PROBE_V2`. The default build also tried `nvidia-drm` and failed on the known Linux 7.2 DRM API mismatch; rerunning with `NV_EXCLUDE_KERNEL_MODULES=nvidia-drm` succeeded. Candidate hashes were `nvidia.ko` `a41d72669b7a91ed464671512cb92e8fff8585293e9c8ef63f82e344e81c0c3d` and UVM `1e4cc4686bb8662bc0098c0ced25eebae9033c151c81c7787e7ecc8517bb962b`.

On boot ID `1773079a-2853-4fe0-8747-1042f6298f2e`, each logging call reported bus/device and a read of BAR0 `0x21C38`: RM GPU0 was bus 3/device 0 with raw `0x01`, and RM GPU1 was bus 4/device 0 with raw `0x3f`. `BDF_STATE` mapped those same instances to BDFs `0000:03:00.0` and `0000:04:00.0`; direct BAR0 snapshots matched. The six mask words remained at baseline and CUDA reported 28 TPC / 56 SM on each card. The signed full-speed pass markers appeared for both GPUs; no GSP initialization failure or Xid appeared.

RM GPU numbering was reversed on the earlier cold boot: GPU0 mapped to bus 4 and GPU1 to bus 3. Use that boot's `BDF_STATE` when reading GPU-indexed logs; the labels can change after reboot. The extra V1 marker with `raw_before=1` under the old bus-4 GPU label did not recur in V2, which read `0x3f` there; that old marker's context remains unexplained.

The stock restore script then restored both modules and a reboot loaded them. On boot ID `c4929f0e-1461-4715-aba5-cae955abb406`, hashes matched stock, both GPUs again reported 56 SM, and neither the V2 marker nor a GSP failure appeared.

The read-only BAR0 snapshots from V2 and the restored-stock boot are saved under `/home/xrip/tmp/cmp50-sm-probe-20261007/`. Compared with the older stock captures, `0x501D20` changed from `0x3f` to `0xBADF1201` on both cards; `0x520500` changed from `0x4044` to `0` on BDF `0000:04:00.0`; and `0x501D78` later read `0xBADF1201` on that BDF. V2 did not write these registers. The raw `0x21C38..0x21C4C` fuse words and `0x501D9C` stayed unchanged. These GPCCS-window candidates vary across captures and are not validated topology masks; the `0xBADFxxxx` values match the known absent-unit response pattern.

The six-window comparison refines this: `0x501D20 + (gpc << 15)` returned `0x3f` for GPC0-GPC4 in the older baseline, but `0xBADF1201` for those GPCs in both V2 and restored-stock captures; GPC5 returned `0xBADF2025` throughout. `0x501D9C` stayed `0x000F0000` for GPC0-GPC4. `0x501D78` was zero in the baseline and V2 capture, but read `0xBADF1201` for GPC0-GPC2 on BDF `0000:04:00.0` after stock restore. These direct BAR0 reads do not provide a stable mask field or prove the GPCCS I/O-port path uses the same register view.

### OBJFUSE table-fill path review (2026-10-07)

The table initializer is a separate function at `0x519B554`, now named `objfuseInitializeAccessSizeFlagsTable_inferred`; IDA had merged it into `sub_519B2AC` after a stack-fail path. It sets the descriptor count to one, allocates a `0x88`-byte descriptor and an 8-byte key table, then calls OBJFUSE slot `+0x278`. A nonzero callback result reaches `sub_521D9FC`, which frees and clears the allocations. At the time of the 2026-10-07 review, one HAL-table branch installed `sub_59227F8` (returns 86), and the exact branch selected for TU102 HalVarIdx 37 was unresolved.

`sub_519B2AC` is a separate keyed-resource cleanup path; its only direct caller is `sub_4C63AD8`, which decrements child-object references and invokes finalizers. That review did not establish the live OBJFUSE descriptor-table state.

Follow-up (2026-10-08): the exact HalVarIdx-37 table branch is now resolved. It selects `objfuseInitializeAccessSizeFlagsTable_inferred` at `+0x270` and `objfuseGetApertureRange_TU102_inferred` at `+0x278`. The provider returns BAR0 base `0x21000` and length `0x1000` for index 0; on success, the initializer creates the child view under OBJGPU route 0 and writes the `(0,0)` key pair. Other HAL-table branches can still install `sub_59227F8` and take the cleanup path. The only direct in-code invocation found for `+0x270` is `objfuseInitializeFubAccessSizeFlags_inferred`, which has no code or data xrefs. Static callback selection and descriptor contents are known; normal-boot invocation and live descriptor state remain unconfirmed.

### Signed-Booter one-bit immediate readback V3 (2026-10-07)

To distinguish an ignored write from a later reset, a new candidate repeated the single-bit write to BDF `0000:03:00.0`, only when bus 3/device 0 had raw `0x21C38 == 1`, and logged `0x21C38` after the signed Booter pass. Candidate hashes were `nvidia.ko` `16c68d868f2b8bb1bbe7d977a83433fdd15dcfdada11eb702ce674da2e367dc6` and UVM `1e4cc4686bb8662bc0098c0ced25eebae9033c151c81c7787e7ecc8517bb962b`.

On boot ID `648cf7ec-548e-499f-a4c1-9a1b7285c1da`, the target BDF logged `raw_before=1` and `raw_after=1`; a second signature call repeated the same values. BDF `0000:04:00.0` logged bus 4/device 0 and `raw_after=0x3f`. The signed full-speed pass completed on both cards, with no GSP failure or Xid. Post-boot BAR0 masks stayed at baseline, and CUDA still reported 56 SM on both cards. The signed Booter write did not change even the immediate target readback.

The stock restore script restored both modules and a reboot loaded them. On boot ID `4538f0b9-f91b-4590-8109-8f52c3014172`, both stock module hashes matched, both cards again reported 56 SM, and no V3 marker or GSP failure appeared. WoL remained enabled in Netplan and `ethtool`.

### Host static-mask one-TPC cache probe (2026-10-07)

A logging-only build first recorded the host `KGRAPHICS_STATIC_INFO` copied from the GSP. On bus 3/BDF `0000:03:00.0`, the host received physical GPC0 mask `0x3e`, logical TPC count 5, three PEs, and TPC-to-PE map `[0,0,1,1,2,2]`. This confirms a disabled TPC0 bit lies in an active GPC and maps to PE0. On bus 4/BDF `0000:04:00.0`, physical GPC0 was absent from `gpcMask`; its zero TPC mask was not a suitable one-bit test target.

A second candidate changed only the host copy for BDF `0000:03:00.0`, physical GPC0: it ORed bit 0 into `tpcMask[0]` and changed logical `tpcCount[0]` from 5 to 6. It made no BAR0 or GSP write. The kernel logged the change, but `nvidia-smi` and CUDA still reported 56 SM on both cards; there were no Xids or GSP startup errors. This host-side cache change alone does not activate an SM.

The stock restore script restored both modules and a reboot loaded them. On boot ID `9b3c1d04-e640-498d-bffb-b5bf3fbb08f2`, both stock hashes matched, both GPUs reported 56 SM, and no probe marker or GSP failure appeared.

### GR core-count and TPC-mask paths are separate (2026-10-07)

IDA tracing of internal `NV2080_CTRL_CMD_INTERNAL_STATIC_KGR_GET_INFO` (`0x20800A2A`) reaches `nv2080CtrlInternalStaticKgrGetInfo_TU102_inferred` (`0x522E7A4`) and `graphicsResolveGrInfoQueryItems_TU102_inferred` (`0x521B920`). The resolver handles public GR info index `0x1D` (`GPU_CORE_COUNT`) through `Graphics.pGetGpuCoreCount` at `+0xB60`. The TU102 HAL installs `kgraphicsGetGpuCoreCount_TU102_inferred` (`0x5291840`) there. It returns the callback at `Graphics + 0x990` shifted left by 8 and does not write registers or masks. The `HalVarIdx 37` group-1 path in the Graphics binder installs `kgraphicsGetGpuCoreCountBase_inferred` (`0x5252ABC`) at `+0x990`; this helper reads private info-list key 24 at record `+0x540`. If that value is invalid, it calls an OBJGPU HAL method at `+0x208` with selector values 20 and 23 and multiplies the results; those selector meanings are unresolved. The reported `3584` implies a `+0x990` result of 14 on this baseline; with 28 active TPCs, that is consistent with 128 CUDA cores per TPC, but does not show how the physical topology was activated.

The active-TPC reader remains a separate source: `graphicsManagerGetActiveTpcMask_TU102_inferred` (`0x52F4A00`) is installed at GraphicsManager slot `+0x128`; it reads OBJFUSE `0xC38 + 4*gpc`, inverts/clips the raw disable word, and returns a mask without writing.

`kgraphicsGetGpuCoreCountBase_inferred` (`0x5252ABC`) and `kgraphicsGetActiveTpcCount_inferred` (`0x5252BAC`) walk the same private-state list at `Graphics + 0x1150`, key `24`. They read adjacent values at record `+0x540` and `+0x544`, respectively. On both cards, public GR info reports 6 GPCs, 3 PEs per GPC, 2 TPCs per PE, and 2 SMs per TPC. The 28 active TPCs therefore represent 14 PE-equivalent units, matching the `+0x540` value inferred as 14 from `3584 / 256`. Each PE holds 4 SMs. A full 18-PE TU102 topology would be 72 SMs, so the observed gap is four PE-equivalent units or 16 SMs. This strongly fits the private-count path, but the private key's meaning, producer, and hardware writability remain unconfirmed. The earlier host mask-cache probe did not alter this list.

The per-card masks divide that four-unit gap cleanly. BDF `03:00.0` has one disabled TPC in GPC0/PE0, one in GPC1/PE0, and all six TPCs disabled in GPC4 (three full PE groups): `0.5 + 0.5 + 3 = 4`. BDF `04:00.0` has all six TPCs disabled in GPC0 and one disabled TPC in GPC1/PE0 and GPC2/PE0: `3 + 0.5 + 0.5 = 4`. This identifies the exact four PE-equivalent units needed per card if the fused TPCs can be restored; it does not establish that those groups are reconfigurable.

Two neighboring Graphics HAL callbacks at `+0x998` and `+0x9A0` also return constant `24`; their selector roles are unresolved and they do not identify a writer for the private-state list.

The public GSP `GET_TPC_MASK` handler (`0x52348C8`) only forwards internal control `0x20800A17`. In the Linux source, `subdeviceCtrlCmdKGrGetTpcMask_IMPL` and `subdeviceCtrlCmdKGrGetNumTpcsForGpc_IMPL` return `KGRAPHICS_STATIC_INFO.floorsweepingMasks.tpcMask[]` and `tpcCount[]`; that structure is copied from Physical RM's floorsweeping query in `kernel_graphics.c:1253-1267`. The one-TPC host probe changed only this mask/count cache. It left the separate `GPU_CORE_COUNT` info path untouched, so its unchanged 56-SM result proves only that the host floorsweeping cache override alone is insufficient. It does not answer whether an earlier GSP mask override can affect GR initialization.

A full scan of the 610.43.03 host GR source found `kgrmgrGetLegacyTpcMask` used only by the public `GET_TPC_MASK` handler; `kgrmgrGetLegacyGpcTpcCount` has no call sites in this source tree. Other direct `floorsweepingMasks` reads only test whether any GPC exists before context creation. This matches the live one-bit result: editing the host cache changes reported topology but does not activate a TPC.

`kgraphicsGetActiveTpcCount_inferred` at `0x5252BAC` remains the supported behavior-based name: the HAL trace connects it to KernelGraphics slot `+0x9A8`, used by the RT-count path. The function reads private info-list key `24` and a valid payload at record `+0x544`; that private key's public meaning is unknown. Do not equate it with public GR info indices: `0x18` is `LITTER_NUM_MIN_FBPS`, `0x1D` is `GPU_CORE_COUNT`, and `0x20` is `LITTER_NUM_SM_PER_TPC`.

The adjacent public GR info index `0x22` (`RT_CORE_COUNT`) uses `Graphics.pGetRtCoreCount` at `+0xB68`; its TU102 implementation reads OBJFUSE ID `0xFF00008E` (BAR0 `0x21168` bit 0), returns zero when that bit is clear, and otherwise reports twice the active TPC count. The historical ten-phase register timeline recorded `0x21168=0` throughout, while the GR tuple still identified TU102 RT; controlled RT dispatch rejected the first ray opcode. Patch `02-cmp50-rt-core-count.patch` changes the public count to 56, but no RT execution enable path is proven.

The producer trace now resolves the key-24 record builder at `0x5263A24`, named `kgraphicsBuildPerGpcTopologyInfo_TU102_inferred` in IDA. It gets a packed per-GPC word through RM selector `0x2608`, stores bits 0-4 at record `+0x560 + 0x1F0*gpc`, and sums them at `+0x540`. The callback `kgraphicsDecodePerGpcPackedCounts_inferred`, bound at `Graphics+0x9D0`, extracts bits 5-9 and returns bit 26 as a validity flag; when set, the builder stores that count at per-GPC record `+0x57C` and sums it at `+0x544`. The public GPU-core-base and active-TPC getters read `+0x540` and `+0x544`, respectively. This is topology summary/cache construction; no TPC mask or reconfiguration register write is visible in this path.

Neighboring callbacks also operate on the same cache: `Graphics+0x9C0` stores bits 21-25 at per-GPC record `+0x570`, `Graphics+0x9B8` reads that field, and `Graphics+0x9C8` sets the entry-valid byte at `+0x574`. These are software record fields, not writes to GPU registers.

`kgraphicsGetCachedPerGpcCount_inferred` returns the low field, which the internal static floorsweeping GET handler copies to `tpcCount[gpc]`. The handler gets `tpcMask[gpc]` separately from the GraphicsManager callback that reads OBJFUSE words. Both paths fill query output; neither changes the mask. The live totals are 14 for `+0x540` and 28 for `+0x544`. Given the reported two TPCs per PE, the low field likely counts PE-equivalent groups and the high field likely counts TPCs. This mapping is an inference from the bit extraction and live totals; the selector `0x2608` schema and private record have not been captured directly.

Another HAL callback, now named `kgraphicsClampPerGpcTpcCountsToCapacity_inferred` at `0x5293880`, only reduces the cached high-field count: if `+0x544` exceeds a GPU-derived capacity, it marks the record and decrements one TPC from the GPC with the largest per-GPC count until the cap is met. It does not raise counts, edit `tpcMask`, or write a register. So far the key-24 consumers found here expose and clamp cached layout; they do not activate disabled TPCs.

The selector `0x2608` read path is now traced through the per-GPC ResourceTree view and its BAR0 fallback below. The cache and mask paths remain read-only. The next target is an earlier reset-time setup or indirect table-driven write that could change the hardware count before this read. No hardware write or candidate module was used.

The existing `rm_issue_rate` utility was used as a read-only RM query on the same baseline boot (`9b3c1d04-e640-498d-bffb-b5bf3fbb08f2`), without reloading modules or rebooting. `nvidia-smi` mapped RM device 0 to BDF `0000:03:00.0` and device 1 to `0000:04:00.0`. Both `NV2080_CTRL_CMD_GR_GET_INFO` calls succeeded and returned `GPU_CORE_COUNT=3584`, `RT_CORE_COUNT=56`, `TENSOR_CORE_COUNT=448`, `LITTER_NUM_GPCS=6`, `LITTER_NUM_TPC_PER_GPC=6`, `LITTER_NUM_PES_PER_GPC=3`, `LITTER_NUM_TPCS_PER_PES=2`, and `LITTER_NUM_SM_PER_TPC=2`; CUDA still reports 56 SM per card. `3584 = 14 * 256 = 56 * 64`, consistent with 14 PE-equivalent units and 4 SM per PE. The RT count is a reported capability value under the existing patch, not proof that RT instructions execute.

### TPC reconfiguration-mask control status (2026-10-07)

The read-only RM probe also sent `NV2080_CTRL_CMD_GR_GET_TPC_RECONFIG_MASK` (`0x2080123B`) with the documented 24-byte ABI for logical GPC indices 0-5. On boot `9b3c1d04-e640-498d-bffb-b5bf3fbb08f2`, all 12 calls on BDFs `0000:03:00.0` and `0000:04:00.0` had `os_error=0` and RM status `0x00000056`; the output masks remained zero from initialization. This control is unavailable in the current driver build. The zero outputs do not mean the hardware has no reconfigurable TPCs. No module was reloaded, no register was written, and no reboot was needed.

The probe also sent GPU-level `NV2080_CTRL_CMD_GPU_GET_TPC_RECONFIG_MASK` (`0x208001E7`, 8-byte ABI) for GPC indices 0-5 on both cards. All 12 calls returned `os_error=0` and RM status `0x00000056` (`NV_ERR_NOT_SUPPORTED`); output masks stayed zero. The 610.43.03 open-source host wrapper is compiled only under `DEBUG || DEVELOP` and forwards to the GR-level GET. These results show that the release RM does not expose either mask GET control. They do not show that no disabled or recoverable TPCs exist.

The read-only probe then sent internal `NV2080_CTRL_CMD_INTERNAL_STATIC_KGR_GET_FLOORSWEEPING_MASKS` (`0x20800A26`, 0x29C0-byte ABI) once to each card. Both returned `os_error=0` and RM status `0x00000056` (`NV_ERR_NOT_SUPPORTED`); the output record remained zero-initialized. The GSP handler exists for internal callers, but this release does not expose it to an external RM client. The probe source now records the exact ABI and reports its six-GPC arrays for use on a build that accepts the query. No reboot, module reload, or GPU write occurred.

The `SET_TPC_PARTITION_MODE` lead is context-scoped. The SDK says it sets the partition mode of a TSG context; `bEnableAllTpcs` applies within that context. The Linux host path is `KernelGraphicsContext` and forwards to the matching internal context control. The GSP handler stores/reads context mode state, separate from device floorsweeping masks. This is not evidence of a way to expose fused-off TPCs.

### Current read-only GPCCS candidate snapshot (2026-10-07)

I ran the parent `../tools/cmp50/bar0_read.py` as a read-only BAR0 snapshot on boot `9b3c1d04-e640-498d-bffb-b5bf3fbb08f2`. RM GPU0 mapped to BDF `0000:03:00.0`; GPU1 mapped to `0000:04:00.0`. The active masks from `0x21C38 + 4*gpc` were:

| BDF | Raw fuse words, GPC0-GPC5 | Active masks, GPC0-GPC5 |
|---|---|---|
| `0000:03:00.0` | `01,02,00,00,3F,00` | `3E,3D,3F,3F,00,3F` |
| `0000:04:00.0` | `3F,01,01,00,00,00` | `00,3E,3E,3F,3F,3F` |

For both cards, direct BAR0 reads of `0x501D20 + (gpc << 15)` returned `0x3F` for GPC0-GPC4; GPC5 returned `0xBADF2025`. `0x501D78 + (gpc << 15)` returned `0x003F0000`, `0x501D9C + (gpc << 15)` returned `0x000F0000`, and `0x501D98 + (gpc << 15)` returned zero for GPC0-GPC4. `0x501D44` read `0x020BDC50` on BDF `03` and `0x0218DC50` on BDF `04` for GPC0-GPC4. The direct `0x20500` read was zero; guessed `0x520500 + (gpc << 15)` aliases were `0x4044` for GPC0 or `0xBADFxxxx` for most other GPCs.

A separate read-only BAR0 sample of `0x409418` returned zero on both cards. GPCCS accesses that address through its command port with a one-hot GPC value; the direct BAR0 value does not reveal the per-GPC command response or identify this register's role.

These direct BAR0 values do not match the fuse-derived masks: GPU0 GPC4 has active mask zero while `0x501D20` reads `0x3F`; GPU1 GPC0 shows the same mismatch. GPC5 has active mask `0x3F` on both cards, yet these candidate offsets return the absent-unit response. This disproves using those direct BAR0 offsets as the active mask and leaves the GPCCS I/O-to-host-BAR0 mapping unresolved. The `0x501D9C` value also does not match the zero input passed by the two stock callers of GPCCS method `0x1A04`. The snapshot made no GPU writes; no reboot or module reload occurred.

Next, resolve the GPCCS I/O command path through `0x1C900`, `0x1CA00`, and `0x1CC00` before selecting any register write candidate. The current BAR0 reads are useful state evidence, not a validated unlock recipe.

### Live GPCCS BAR0 candidate read (2026-10-07, boot `9b3c1d04-e640-498d-bffb-b5bf3fbb08f2`)

I also sampled the alternate `+0x20000` BAR0 view (`0x521D20/78/9C + (gpc << 15)`). On both cards GPC0 returned the same values as the direct GPC4 window (`0x3F`, `0x003F0000`, `0x000F0000`); GPC1 returned `0xBADF2025`, and GPC2-GPC5 returned `0xBADF1100`. This offset shift does not produce the six per-GPC values expected from the GPCCS path.

I ran the existing `bar0_read.py` collector on both GPUs with its read-only `resource0` mapping. `nvidia-smi` mapped RM GPU0 to BDF `0000:03:00.0` and GPU1 to `0000:04:00.0`. The raw `0x21C38..0x21C4C` words matched the fuse masks already recorded above. For each GPU, host BAR0 reads at `0x501D20 + (gpc << 15)` returned `0x3F` for GPC0-GPC4; GPC5 returned `0xBADF2025`. Reads at `0x501D78 + (gpc << 15)` returned `0x003F0000` for GPC0-GPC4; `0x501D9C + (gpc << 15)` returned `0x000F0000`, and `0x501D98 + (gpc << 15)` returned zero for those GPCs. `0x501D44` read `0x020BDC50` on BDF `03` and `0x0218DC50` on BDF `04` for GPC0-GPC4.

These candidate values do not match the fuse-derived active masks: for example, GPU0 GPC4 has active mask zero but the `0x501D20` read is `0x3F`; GPU1 GPC0 has active mask zero and the same candidate read is `0x3F`. GPC5 is active on both cards yet these direct BAR0 offsets return the `0xBADFxxxx` absent-unit response. The GPCCS I/O register path therefore is not proven to be the same view as these direct BAR0 offsets. This read also leaves the mismatch between stock `0x1A04` callers passing zero to `0x501D9C` and the host BAR0 readback of `0x000F0000` unresolved.

Next, trace how GPCCS I/O base `0x1C900` and command/data ports `0x1CA00`/`0x1CC00` map to hardware registers. Do not treat the direct BAR0 `0x501Dxx` values as an active TPC mask or write target until that mapping is known. The collector made no GPU writes; I did not reboot or reload modules.

### Additional read-only GPC-window candidates (2026-10-08)

I ran the updated collector once with its `O_RDONLY`/`ACCESS_READ` mapping on BDFs `0000:03:00.0` and `0000:04:00.0`, on boot `9b3c1d04-e640-498d-bffb-b5bf3fbb08f2`. `nvidia-smi` mapped GPU0 to BDF 03 and GPU1 to BDF 04. No reboot, module reload, or GPU write occurred.

Both cards returned the same direct BAR0 candidate values:

| Offset per GPC | GPC0-GPC4 | GPC5 |
|---|---|---|
| `0x5001F4` | `1E000` each | `BADF2025` |
| `0x500C30` | `01,01,09,09,09` | `BADF2025` |
| `0x500C34` | `0A,0A,12,12,12` | `BADF2025` |
| `0x500C38` | `14,14,24,24,24` | `BADF2025` |
| `0x500C3C` | `BADF5040` each | `BADF2025` |
| `0x504520` | `3F` each | `BADF2025` |
| `0x504588` / `0x50458C` | `4BF,711,966,BE7,E68` | `BADF2025` |
| `0x504590` | `482` each | `BADF2025` |

These direct BAR0 values are not the per-card active TPC masks: BDF 03 GPC4 and BDF 04 GPC0 have active mask zero but `0x504520` reads `0x3F`; GPC5 is active on both cards but these candidate windows return `BADF2025`. The C30-C3C and 5045xx values are the same across cards with different fuse masks. This narrows the direct host view to setup/state values or aliases; it does not prove that GPCCS I/O reads those same values or that any candidate controls TPC activation.

### Additional offline GSP checks (2026-10-08)

- The static TU10x OBJFUSE metadata table has 86 records of 24 bytes. Rows 2-5 list offsets `0xC38..0xC44` mapped to `0x3C08..0x3C14`; rows 6-9 repeat those offsets mapped to `0x3C18..0x3C24`. No `0xC48` or `0xC4C` row was found. Field meanings remain unknown. TU102 HAL selector 37 installs `objfuseAccessMetadataTableUnsupported_stub`, so these rows do not establish a TU102 write path.
- The architecture-selected netlist table contains one TU102 image with 40 regions and region `0x12 = 0x18`. The other records are for TU106, TU116, TU117, TU104, and GA100. They are not alternate TU102 topology profiles.
- Instruction-level review shows `objfuseAccessRegisteredRegister` calls a registered owner's vtable slot `+0x28`; it has no direct call to `gpuWriteRegViaAperture`. The apparent xref at `0x5184E38` is `ebreak` fall-through from the prior function, not a writer call. Six actual calls or tail calls reach the aperture writer. No stock C38 TPC-mask caller was found in the audited GSP paths.
- This offline GSP pass made no live host read or write, module reload, or reboot. Live results follow.
- Local public TU102 headers do not define GPCCS I/O ports `0x1C900`, `0x1CA00`, or `0x1CC00`, or the `0x501Dxx` candidate registers. `dev_falcon_v4.h` covers Falcon core registers; `dev_fault.h` only labels GPCCS as fault client `0x12`. The GPCCS I/O-to-BAR0 mapping remains unknown.

### Live CMP50HX baseline (2026-10-08)

On host `192.168.1.224`, driver `610.43.03`, both CMP50HX cards were idle before probes. CUDA Driver API `cuDeviceGetAttribute(CU_DEVICE_ATTRIBUTE_MULTIPROCESSOR_COUNT=16)` reported 56 SMs on BDFs `03:00.0` and `04:00.0`.

The read-only BAR0 snapshot read fuse words at `0x21C38 + 4*gpc`; the inferred active mask is `(~raw) & 0x3F`:

| BDF | Raw fuse words, GPC0–5 | Active masks, GPC0–5 | Active TPCs | CUDA SMs |
|---|---|---|---:|---:|
| `03:00.0` | `01, 02, 00, 00, 3F, 00` | `3E, 3D, 3F, 3F, 00, 3F` | 28 | 56 |
| `04:00.0` | `3F, 01, 01, 00, 00, 00` | `00, 3E, 3E, 3F, 3F, 3F` | 28 | 56 |

Each mask has six TPC positions. The two cards each have eight clear positions out of 36, matching a possible 16-SM increase if all eight TPCs are usable. TU102 has two SMs per TPC and 36 TPCs/72 SMs in its full configuration ([NVIDIA Turing architecture](https://developer.nvidia.com/blog/nvidia-turing-architecture-in-depth/)). This is a count match, not proof that the disabled TPCs can be enabled.

The host BAR0 read at direct offset `0x20500` returned zero on both cards. Guessed `0x501D78 + (gpc << 15)` BAR0 reads returned zero for most GPCs and `0xBADF2025` for GPC5. These reads do not expose the GPCCS I/O value or prove that BAR0 maps the internal `0x501D78` register.

The Vulkan probe reports RT extensions and features, but the ray-query smoke test (1,024 rays) on `03:00.0` failed at `vkQueueWaitIdle` with `VK_ERROR_DEVICE_LOST` (`-4`). The kernel logged NVRM Xid 109, `CTX SWITCH TIMEOUT`, at `06:12:43` for PID `174775`, process `vulkan_ray_quer`, channel `0x12`, info `0x4c010`. Afterward `nvidia-smi` still saw both GPUs at `0 MiB`, `0%` utilization. No BAR0 write, module reload, or reboot was made. No more GPU workloads were run after this Xid.

A later GET-only RM query on device indices 0 and 1 used commands `0x2080123B` (`GR_GET_TPC_RECONFIG_MASK`), `0x208001E7` (`GPU_GET_TPC_RECONFIG_MASK`), and `0x20800A26` (internal floorsweeping masks). All three returned RM status `0x56` (`NV_ERR_NOT_SUPPORTED`, per [NVIDIA's status-code header](https://github.com/NVIDIA/nvidia-persistenced/blob/main/nvstatuscodes.h)). The zero output masks from these failed calls are not valid mask data. The first GR-level request used default `grRouteInfo={flags=0, route=0}`; a GET-only retry on GPU index 1 used `flags=TYPE_ENGID` and `route=GRAPHICS (0x1)`, but still returned `0x56` for every GPC. The GPU-level reconfiguration-mask API and internal floorsweeping query also remain unsupported. `GR_GET_INFO` succeeded on both cards and reported `GPU_CORE_COUNT=3584`, six GPCs, six TPC slots per GPC, two TPCs per PES, and two SMs per TPC.

A later GET-only call to the distinct public `GR_GET_TPC_MASK` control (`0x2080122B`) used `grRouteInfo={flags=TYPE_ENGID, route=GRAPHICS (0x1)}` and succeeded (RM status `0`) for GPCs 0-5 on both cards. Its masks exactly matched the fuse-derived masks above: BDF `03:00.0` returned `3E,3D,3F,3F,00,3F`; BDF `04:00.0` returned `00,3E,3E,3F,3F,3F`. NVIDIA's host implementation returns `KGRAPHICS_STATIC_INFO.floorsweepingMasks.tpcMask[]` or its legacy cached copy (`kernel_graphics.c`, `subdeviceCtrlCmdKGrGetTpcMask_IMPL`), and the GSP wrapper forwards internal control `0x20800A17`; neither path is a setter. This confirms the live reported mask and the earlier BAR0 baseline. It does not show that the eight clear TPC positions per card can be activated. The prior reconfiguration-mask GETs remain unsupported. This query made no GPU write, workload, module reload, or reboot.

The GSP command table registers internal control `0x20800A17` at `0x405EA78` with a `0x20`-byte parameter size and handler `0x51F9ED4`. That handler copies three input slots at `0x120`-byte strides into software-cache slots at `0x130`-byte strides rooted at `qword_43894F8 + 0x1D0`; it has no visible MMIO write. The public one-GPC `GR_GET_TPC_MASK` structure contains `grRouteInfo`, `gpcId`, and `tpcMask`, so its wrapper's 0x20-byte input does not explain the bulk-copy layout. This ABI/transport relation remains unresolved. The successful Linux RM GET query reads the host floorsweeping cache and should not be treated as proof that this GSP handler ran. Do not treat `0x20800A17` as a TPC activation control without resolving that mismatch.

### Per-GPC selector `0x2608` read path (offline, 2026-10-08)

`kgraphicsQueryPerGpcTopologyWord_0x2608_inferred` (`0x52553A0`) builds the selector path `{1, gpcId}`, resolves the per-GPC Graphics resource, then calls its read32 vtable slot with selector `0x2608`. The generic view fallback maps the read to PGRAPH BAR0 `0x502608 + 0x8000*gpcId`; a registered read hook may intercept it. The recorded read-only values have low five bits `[5,5,6,6,6]` on logical GPC0..4 for both cards, matching the compacted active-fuse TPC counts. The high fields and any hook override remain unknown. This is a count/report path, not a verified TPC activation method.

### Rejected direct-add GPCCS BAR0 alias (2026-10-08)

The earlier read-only collector tested `0x520500 + (gpc << 15)` by adding I/O address `0x20500` to the base that GPCCS method `0xF66` writes through I/O port `0x1C900`. This was the wrong host alias: Falcon I/O uses a per-engine host window and address conversion, recorded below. Those older `0x520500` reads returned `0x4044`, zero, or `0xBADFxxxx` and do not report the value at Falcon I/O `0x20500`. Direct BAR0 `0x20500` reads also returned zero. No remote write or workload was used for the old captures.

### Read-only BAR0 probe of GPCCS target `0x409418` (2026-10-08)

The GPCCS mailbox path sends per-GPC values through helper `0x337` to target `0x409418`. A read-only `/sys/bus/pci/.../resource0` probe read candidate windows at `0x409418 + (gpc << 15)` on both cards. BDF `03:00.0` and BDF `04:00.0` returned the same sequence for GPC0-5: `00000000, BADF5040, BADF1100, BADF1100, BADF1100, BADF1100`. The `BADFxxxx` values match the local absent-unit response pattern. The direct BAR0 view therefore did not expose the per-GPC value sent through GPCCS; this result does not name `0x409418` or prove its effect on TPC topology. The probe opened BAR0 with `O_RDONLY` and `mmap.ACCESS_READ`; it made no GPU write, workload, module change, or reboot.

### Exact FUC6 callsite arguments (2026-10-08)

The embedded GPCCS IMEM was inflated from the GSP BINDATA using raw DEFLATE and verified against the recorded production hash. Its exact FUC6 disassembly shows methods at IMEM byte offsets `0x640` and `0x55E` each set `r11=1`, shift it by the current GPC ID, set `r10=0x409418`, and call wrapper `0x337`. Thus the data sent to `0x409418` is `1 << gpcId`, a one-hot GPC selector. Method `0x55E` separately builds `D[0xA64] = (mailboxPayload & 0x1FF) | ((I/O[0x20500] & 0x3F) << 16)`; method `0xDF4` later sends that record to `0x501D78 + (gpc << 15)`. The `0x66E` setup method writes table-derived values to `0x504520/0x504588/0x50458C/0x504590`, then sends constant `0x3F` to `0x501D20 + (gpc << 15)`. These are real initialization writes, but their register effects are still unknown; the `0x409418` data is not an SM mask.

### Falcon I/O host-window map (2026-10-08)

The local envytools register database places GPC blocks at BAR0 base `0x500000` with `0x8000` stride; its GPC context-control block at offset `0x2000` uses the Falcon register group. This gives the candidate GPCCS Falcon host-window base `0x502000 + (gpc << 15)`. The upstream [Falcon I/O notes](https://github.com/envytools/envytools/blob/master/docs/hw/falcon/io.rst) describe the indexed host mapping and place `HOST_IO_INDEX` at Falcon I/O `0x2B00` for v4+ units.

Read-only BAR0 samples from both cards at that base plus `0xAC` returned `0x3F` for GPC0-4, matching the v4+ `HOST_IO_INDEX` value; GPC5 returned `0xBADF2025`. At the same host windows, offsets `+0x724` and `+0x814` returned `0x500000 + (gpc << 15)` and `0x3F` for GPC0-4, respectively. These offsets correspond to Falcon I/O `0x1C900` and the `0x20500` page when `HOST_IO_INDEX=0`; the live index is `0x3F`, so they address the aliases `0x1C9FC` and `0x205FC`. The matching `0x1C900` value shows that port is duplicated across index aliases. The Falcon docs say most I/O registers ignore bits 2-7, so `0x205FC` likely aliases `0x20500`, but its indexed status is not documented here. If so, `I/O[0x20500]` is `0x3F` for GPC0-4 on both cards and does not equal their fuse-derived active TPC masks. GPC5 remains unreadable through this host window. All reads used `O_RDONLY` and `mmap.ACCESS_READ`; no GPU write, workload, module change, or reboot occurred.

### Read-only per-GPC topology read at `0x5001F4` (2026-10-08)

The FUC selector `0x1A` method `0x1C77` reads `0x5001F4 + (gpc << 15)` through helper `0x26A`, then shifts the returned word right by eight, adds one, and passes it to method `0x1A72` with `r11=4` and `r12=1`. A direct BAR0 `resource0` read of the same candidate offsets returned `0x0001E000` for GPC0-4 on both BDFs and `0xBADF2025` for GPC5. Thus the value supplied to `0x1A72` is `0x1E1` on the five readable windows, and it is uniform across both cards despite their different fuse masks. This is not the active TPC mask; the meaning of the count-like `0x1E1` parameter and its setup-table effects remains unknown. The probe used `O_RDONLY` and `mmap.ACCESS_READ`; no GPU write, workload, module change, or reboot occurred.

### Read-only per-TPC setup-register scan (2026-10-08)

The FUC computes the `0x504520` target as `0x504520 + ((slot + (gpc << 4)) << 11)`, matching the RNN GPC TPC array at offset `0x4000` with `0x800` stride. A read-only scan of six slots in GPC0-4 on both cards found `0x504520=0x3F` and `0x504590=0x482` for every readable slot. The `0x504588` and `0x50458C` values were identical across both cards and followed the same slot sequence: GPC0 `4BF,4EB,517,543,56F,BADF1300`; GPC1 `711,73D,769,795,7C1,BADF1300`; GPC2 `966,992,9BE,9EA,A16,A42`; GPC3 `BE7,C13,C3F,C6B,C97,CC3`; GPC4 `E68,E94,EC0,EEC,F18,F44`. These values do not track the different fuse masks, so they are setup/mapping data rather than a live active-TPC mask. `BADF1300` at slot5 for GPC0/1 also conflicts with interpreting that BAR0 slot as physical TPC5; the host slot-to-physical-TPC mapping remains unknown. The scan used `O_RDONLY` and `mmap.ACCESS_READ`; no GPU write, workload, module change, or reboot occurred.

### GPCCS DMEM table is built at runtime (2026-10-08)

The GSP BINDATA raw-DEFLATE stream inflates to `0x1ECC8` bytes. The GPCCS IMEM at netlist offset `0x8940` is `0x3128` bytes and matches the saved production SHA-256 `f8a57f19da68a98131dcb736d66ceae7cd145e1de214427866b8036a7b713c4b`. The GPCCS DMEM image was found at offset `0xBA68`; its `0xB50` bytes match SHA-256 `11a54e23a2443b236e0bc38384792cd5a7ef2902c8c8bdfac33fce31cfc21dbf`. Initial dwords at `0x700`, `0x704`, `0x70C`, `0x798`, `0x7A0`, `0x7E4`, `0x7E8`, `0x7EC`, `0xA08`, `0xA34`, `0xA64`, `0xA68`, `0xAA4`, and `0xAAC` are zero. Thus the `0x66E` table inputs are not baked mask values; runtime GPCCS/FECS setup fills them. The FECS producer for `DMEM[0x798]` is traced below; the other table inputs remain under review.

### Read-only repeat of GPCCS setup-register candidates (2026-10-08)

A fresh `O_RDONLY` BAR0 read on the same boot found the raw `0x21C38 + 4*gpc` fuse words unchanged: BDF `03:00.0` had `01,02,00,00,3F,00`; BDF `04:00.0` had `3F,01,01,00,00,00`. At direct per-GPC windows, both cards returned `0x504520: 3F,3F,3F,3F,3F,BADF2025`; `0x504588` and `0x50458C`: `4BF,711,966,BE7,E68,BADF2025`; and `0x504590: 482,482,482,482,482,BADF2025`. These setup values are identical across the cards despite different fuse masks. They do not report the active TPC masks or prove an unlock effect. No GPU write, workload, module change, or reboot occurred.

The same Falcon-window probe read `base + 0x618`, the host alias for GPCCS I/O `0x18600` under the indexed mapping. It returned GPC IDs `0,1,2,3,4` on both cards; GPC5 returned `0xBADF2025`. This matches the FUC startup method `0xF66`, which reads `I/O[0x18600] & 0x1F` to set its GPC ID. It supports the `0x502000 + (gpc << 15)` host-window map for GPC0-4. GPC5's different mapping remains unresolved; public RM still reports active TPCs in GPC5 on both cards.

The same read-only host window sampled two more inputs to the runtime DMEM table. The alias for `I/O[0x18200]` returned `0x00040005` for GPC0-1 and `0x00040006` for GPC2-4 on both cards; the FUC masks this value to `0x1F` for `DMEM[0xAA8]`. The alias for `I/O[0x22000]` returned `0x4` on GPC0-4; FUC method `0x1D71` stores this in `DMEM[0x704]`. The paired per-GPC read of `0x504530 + (gpc << 15)` returned `0x2` for GPC0-4 and feeds `DMEM[0x708]`. These values are uniform across cards with different fuse masks, so they are topology/setup inputs rather than the active-TPC mask. GPC5 again returned `0xBADF2025`. All reads used `O_RDONLY` and `mmap.ACCESS_READ`.

### Selector `0x1D` writes the per-TPC setup seed (2026-10-08)

The exact dispatcher maps selector `0x1D` to the handler at IMEM `0x2E6C`. It stores `r11 & 0xFFFF` in `DMEM[0x798]`. Method `0x66E` reads that word and writes it through helper `0x337` to each TPC-slot register at `0x504520 + ((slot + (gpc << 4)) << 11)`. The read-only scan found `0x504520=0x3F` for every readable slot, including slots disabled by the fuse masks. The FECS sender is now traced below. The register value is a full-slot setup value, not the active-TPC mask; it does not show that disabled TPCs can be enabled.

### FECS producer for GPCCS selector `0x1D` (2026-10-08)

The TU102 BINDATA region table starts at offset `0x08` and has 40 entries. It identifies FECS IMEM as region `0x01` at offset `0x1E8`, size `0x72BD` (SHA-256 `1be861e5ce2eb6349d5a24d91b4280735c09a217941485e9eace9d3e80572cea`), and FECS DMEM as region `0x00` at offset `0x74A8`, size `0x1498` (SHA-256 `a8b25b50bc4bab115f0f17516d5a3331f1a48672db2b00a90af73af0255ec7cd`). This corrects the earlier tentative region `0x04` extraction: region `0x04` is a distinct blob, not FECS IMEM. Its role remains unknown. GPCCS is region `0x03` IMEM plus region `0x02` DMEM as recorded above.

The region `0x01` image decodes as Falcon FUC6. FECS code at `0x424B–0x42E7` reads six values from `0x502800 + (gpc << 15)` through helper `0x88D`, stores each on its stack frame, and adds each value to `DMEM[0x119C]`. It then starts with `r2 = arithmetic_shift_right(DMEM[0x119C], 8)`. For each GPC it writes `r2` to `0x502500 + (gpc << 15)`, writes selector `0x1D` to `0x502504 + (gpc << 15)`, and adds that GPC's saved input shifted right by eight before the next iteration. This is the FECS-to-GPCCS producer for the `DMEM[0x798]` setup seed. The exact run-time `DMEM[0x119C]` and each selector payload were not captured.

A read-only BAR0 snapshot on both cards returned `0x4` at `0x502800 + (gpc << 15)` for GPC0–4 and `0xBADF2025` for GPC5. Existing read-only per-TPC reads returned `0x3F` at `0x504520` for every readable slot, including fuse-disabled TPC slots; public `GR_GET_TPC_MASK` still reports the lower fuse-derived masks. The FECS/GPCCS path therefore sets a uniform slot setup field. It is not evidence of an active-TPC override or an SM unlock.

### GPCCS packed record at `0x501D78` (2026-10-08)

Method `0x55E` stores its incoming `r11` value in `DMEM[0xA60]`, keeps the low nine payload bits, then builds `DMEM[0xA64] = (payload & 0x1FF) | ((DMEM[0xA68] & 0x3F) << 16)`. Method `0xDF4` writes that record to `0x501D78 + (gpc << 15)`. The separate write to `0x409418` sends `1 << gpcId`; it does not send `DMEM[0xA64]` or a TPC mask.

Read-only direct BAR0 reads at `0x501D78 + (gpc << 15)` returned `0x003F0000` for GPC0–4 on both cards; GPC5 returned the absent-unit value. This is consistent with the record's six high bits being `0x3F` and its low nine bits being zero. The value is uniform across GPCs with different fuse masks. The direct host view does not prove all register semantics, but this record does not expose the live per-GPC active-TPC mask.

### Selector `0x1A` TPC setup routine (2026-10-08)

GPCCS code at IMEM `0x1C77` reads `0x5001F4 + (gpc << 15)`, shifts right by eight, adds one, and calls FUC routine `0x1A72` with `r10=0x1E1`, `r11=4`, and `r12=1` on the readable GPC windows. Routine `0x1A72` builds per-TPC table state from engine reads, then the caller invokes `0x66E` and continues per-slot setup. The path also writes constant `0x3F` to `0x501D20 + (gpc << 15)`. The source value `0x5001F4` was `0x1E000` on GPC0–4 on both cards, regardless of their different fuse masks. This is a uniform setup path; no active-TPC mask or fuse override was found in this dataflow. The meanings of the other setup fields remain unknown.

### Conditional write of `0x80000000` to `0x501D20` (2026-10-08)

The shared GPCCS handler at IMEM `0x2A2B` copies incoming `r11` to `r1` and tests only `r1 & 1` before its optional write of `0x80000000` to `0x501D20 + (gpc << 15)`. Its two static callers select `r12=2` and `r12=1`; neither supplies a TPC mask. Both paths join at `0x2B2F`, where the code later writes the fixed value `0x3F` to the same per-GPC register, then writes the one-hot GPC selector to `0x409418`. The `0x80000000` operation's hardware meaning is unknown, but this dataflow shows it is a conditional setup action; it does not carry or select the incoming TPC mask. Live `0x501D20` readback remains `0x3F` even on fuse-disabled GPC slots.

### GRMGR floorsweep query direction (2026-10-08)

The local 610.43.03 vGPU RPC serializer handles `NV2080_CTRL_GRMGR_GR_FS_INFO_QUERY_TPC_MASK` as a query: it copies `gpcId` under `COPY_INPUT_PARAMETERS` and copies `tpcMask` under `COPY_OUTPUT_PARAMETERS`. The enclosing control is named `NV2080_CTRL_CMD_GRMGR_GET_GR_FS_INFO`; RPC enum `CTRL_GRMGR_GET_GR_FS_INFO` is 148. This path carries a reported mask through RPC and does not provide a TPC-mask setter.

### `GPU_EXEC_REG_OPS` path on current TU102 GSP (2026-10-08)

The SDK defines `NV2080_CTRL_CMD_GPU_EXEC_REG_OPS` with `GLOBAL` 32-bit reads and writes. In the local 610.43.03 subdevice handler, `subdeviceCtrlCmdGpuExecRegOps_cmn` validates offsets, then routes `IS_GSP_CLIENT` calls through `NV_RM_RPC_GPU_EXEC_REG_OPS`; it does not execute a register op locally. The architecture-specific `rpcHalIfacesSetup_TU102` table assigns `rpcGpuExecRegOps_STUB` at the `rpcGpuExecRegOps` slot; that stub returns `NV_VGPU_MSG_RESULT_RPC_UNKNOWN_FUNCTION`. `gpuValidateRegOps` also rejects GSP-plugin clients. Thus this is not a working global-register write path through the current Turing GSP. A non-GSP CPU-RM route is not verified here, and a generic register-write API would not by itself prove that any Turing register changes the active-SM mask.

A read-only `nvidia-smi -q -d GSP_FIRMWARE_VERSION` query reported GSP firmware `610.43.03` on both BDFs `03:00.0` and `04:00.0`. No `GPU_EXEC_REG_OPS` request, GPU write, workload, driver change, or reboot was made.

### GPCCS writes to per-GPC offsets `0x5001E8/0x5001EC` (2026-10-08)

Selector `0x1C` maps to FUC routine `0x53F`, which stores the incoming `r11` payload at `DMEM[0xA90]` and sends `1 << gpcId` to `0x409418`. Selector `0x1D` stores its low 16 bits at `DMEM[0x798]`. Under a `DMEM[0x704]` flag check, code at `0x2167` adds `DMEM[0xA90]` to `DMEM[0x798] & 0xFFFF`, writes the result to `0x5001EC + (gpc << 15)`, then writes command value `8` to `0x5001E8 + (gpc << 15)`. A second path at `0x2615` uses a context value plus `DMEM[0xA90]`, writes that data to `0x5001EC`, and writes command value `2` to `0x5001E8`.

One `O_RDONLY` BAR0 snapshot on both cards read `0` from `0x5001E8` for GPC0–4 and these `0x5001EC` values for GPC0–4: BDF `03:00.0` = `C7A6D211, 22F61C22, 7F973733, 3AFB2867, 05815013`; BDF `04:00.0` = `62461142, 20746A3F, D9E2C2B0, CEFE122C, 04B87A29`. GPC5 returned `0xBADF2025` for both offsets. The `0x5001E8` register has command/status behavior: FECS polls bits `2–3` there until they clear. The local Turing register name and meaning of the `0x5001EC` data remain unknown. The 32-bit `0x1EC` values are not the direct six-bit fuse masks. Selector `0x1C`'s sender and the effect of commands `2` and `8` remain open.
One `O_RDONLY` BAR0 snapshot on both cards read `0` from `0x5001E8` for GPC0–4 and these `0x5001EC` values for GPC0–4: BDF `03:00.0` = `C7A6D211, 22F61C22, 7F973733, 3AFB2867, 05815013`; BDF `04:00.0` = `62461142, 20746A3F, D9E2C2B0, CEFE122C, 04B87A29`. GPC5 returned `0xBADF2025` for both offsets. The `0x5001E8` register has command/status behavior: FECS polls bits `2–3` there until they clear. The local Turing register name and meaning of the `0x5001EC` data remain unknown. Across the ten readable GPCs, no contiguous six-bit slice of these `0x5001EC` words equals that GPC's live fuse mask. This does not rule out a transformed encoding. Selector `0x1C`'s sender and the effect of commands `2` and `8` remain open.

### FECS waits on GPC port `0x5001E8` status bits (2026-10-08)

FECS IMEM region `0x01` at offset `0x4B70` checks `DMEM[0x121C]`. If it is zero, the loop reads `0x5001E8 + (gpc << 15)` through helper `0x88D`, extracts bits `2–3`, and waits while they are nonzero for the GPC count in `DMEM[0x12F8]`. It then continues to later status handling. This confirms that `0x5001E8` has a command-completion/status field and supports the inference that GPCCS writes `2` or `8` are command triggers. It does not identify the `0x5001EC` data meaning or show an SM-mask change.

### Selector `0x1C` arrives through the GPCCS Falcon FIFO (2026-10-08)

GPCCS FUC code at IMEM `0xEFC–0xF08` reads command words from `I[0x1A00 + index*4]` and data words from `I[0x1900 + index*4]`, then passes them to the queue filter at `0x9BF`. The local envytools Falcon I/O map names these ports `FIFO_CMD` and `FIFO_DATA`. The command ring later dispatches selector `0x1C` to `0x2E12` and helper `0x53F`, which saves its data at `DMEM[0xA90]`. The FECS IMEM has no direct `r11=0x1C` command. A targeted search of local open-RM source found no FIFO sender; whether PFIFO or another internal GR path submits this selector remains unknown.

### GPCCS FIFO event `4` TPC readiness path (2026-10-08)

The GPCCS FIFO filter routes event IDs `4` and `7` through queue writer `0x8D3`; consumer `0xC3E` dispatches both to routine `0xB63`. That routine ignores the queued event payload. It writes fixed `0x40000000` to `0x501D50 + (gpc << 15)`, then polls bit 30 at each TPC slot address `0x50455C + ((slot + (gpc << 4)) << 11)` for `DMEM[0xAA8]` slots. It next polls bits 18–20 of `0x502C80 + (gpc << 15)` until they equal `7`, then sends a one-hot GPC selector to `0x40941C`. It takes no TPC mask input; this is a GPC/TPC readiness or bring-up candidate, not a proven SM-enable command.

`DMEM[0xAA8]` is loaded from GPCCS I/O `0x18200 & 0x1F`; read-only host aliases gave `5` for GPC0–1 and `6` for GPC2–4 on both cards. These are slot counts, not the active TPC masks: BDF `04:00.0` GPC0 has fuse mask `0x00` but count `5`, and BDF `03:00.0` GPC4 has mask `0x00` but count `6`. A targeted `O_RDONLY` BAR0 read returned `0` at `0x501D50` for GPC0–4, `0x2` at every readable `0x50455C` slot (including fuse-disabled slots), and `0x01000000` at `0x502C80` for most readable GPCs (`0` at BDF `04:00.0` GPC0). These host values do not contain the FUC's expected status bits. The internal access helper may see a different view, or event `4` may not have run in this state; the hardware meaning remains unresolved.

### GPCCS error-injection control is not a TPC-mask setter (2026-10-08)

The local SDK describes `NV208F_CTRL_CMD_GR_INJECT_CTXSW_UCODE_ERROR` (`0x208F1206`) as an error injection control. Its error types include a warning, partial or full GR reset, and GPU reset; `bInjectGpccs` chooses GPCCS versus FECS. It has no TPC-mask input, and its implementation is absent from the local open source tree. It was not invoked on the remote host.

### GPCCS FIFO base selection (2026-10-08)

GPCCS FUC code at IMEM `0x2F96–0x3001` reads `0x88000`, `0x214D8`, and `0x2156C`. It selects the first nonzero low-16-bit value in this order: `0x214D8`, then `0x2156C`, then the high 16 bits of `0x88000`. It checks that the result is in `0x1E00–0x1E7F`, writes it to Falcon I/O `0x20E00`, then enables FIFO access with `I[0x1200]=2`.

A read-only BAR0 query on both cards returned `0x88000=0x1E0910DE`, `0x214D8=0x1E09`, and `0x2156C=0x1E49`; thus the current selected base is `0x1E09`, and `0x1E49` is the fallback. These inputs match on both cards and do not track fuse masks. Local register databases and published TU102 headers do not name these fields. This identifies FIFO setup, but it does not identify the producer of selector `0x1C` or explain TPC activation.

### Upstream PGRAPH map cross-check (2026-10-08)

A fresh shallow clone of canonical envytools at `f102b82381f3f11cee113d16374c87091db039d9` places PGRAPH at BAR0 `0x400000`, its GPC array at PGRAPH `+0x100000` with `0x8000` stride, and TPC/CTXCTL sub-blocks at GPC `+0x1800`/`+0x2000`. This locates the GPCCS targets `0x5001E8/0x5001EC` at GPC-relative `+0x1E8/+0x1EC`. The database has no named GPC registers at those offsets or at `0x1D20/0x1D44/0x1D78`. Its numeric `0x1E8` matches are inside different TPC/PPC blocks: TPC `HW_CGBLK4` on GK104+ or `HW_BLK2` on GF100–GK104, and PPC `HW_BLK1`. These names do not describe the GPCCS GPC-relative ports. The public map is a generic GF100-forward template, not proof of undocumented TU102 register semantics; the `0x5001EC` effect and SM-enable path remain unresolved.

### TU102 and GA100 FUC6 comparison (2026-10-08)

The active GSP IDB contains both architecture netlists. GA100 BINDATA record `g_bindataGrNetlist_GA100_inferred` at `0x4BF4450` expands to `0x2CE00` bytes and 50 regions. Its FECS IMEM is region `0x01` (`0x7C79` bytes, SHA-256 `f538ef1aa1f0507d42a39c66957a2b80013e43ecdd691a2d36cb4229008ca654`); GPCCS IMEM is region `0x03` (`0x3D04` bytes, SHA-256 `b1069cc59cb2959f555238a7100477ff3ec835620a428cee851e985a7d4abd1b`). I extracted those and the matching TU102 regions from the active IDB and disassembled all four with the local envytools FUC6 decoder.

Both architectures' GPCCS images reference the same candidate register set: `0x5001E8/0x5001EC`, `0x501D20/0x501D44/0x501D78/0x501D9C`, `0x409418`, and `0x504520`. Both FECS images poll `0x5001E8` bits 2–3. In both GPCCS images, setup paths write data to `0x5001EC`, then issue command `8` or `2` to `0x5001E8`; other paths submit fixed `0x3F` to `0x501D20` and one-hot GPC values through `0x409418`. TU102 uses helper `0x337` and DMEM fields such as `0xA90`; GA100 uses helper `0x202` and different DMEM fields such as `0xAC8`. The code and data layout are not byte-for-byte portable.

These are architecture-shared firmware setup paths, not evidence of the CMP170HX unlock operation: on TU102, the readable `0x501D20` and `0x501D78` BAR0 values remain uniform across different fuse masks. Neither architecture's FECS or GPCCS IMEM contains literal `0x820A40` or `0x820C38` references. This supports the inference that the GA100 patch's `0x820A40` write is a separate host-side register operation; it does not identify a TU102 equivalent or prove the candidate register effects.

### Read-only probe of GA100 override addresses on TU102 (2026-10-08)

Using `sudo -n` only to access PCI `resource0`, I read `0x820A40 + 4*gpc` and `0x820C38 + 4*gpc` for GPC0–5 on both CMP50HX cards. All 24 `O_RDONLY`/`mmap.ACCESS_READ` reads returned `0xBADF5040`, the known absent-unit response. The GA100 patch's exact BAR0 addresses therefore do not map to accessible TU102 GPC registers; copying those offsets cannot port the patch. No GPU write, workload, driver change, or reboot occurred. This does not rule out a different indirect or unpublished Turing control.

I also tested the same relative offsets under the TU102 PGRAPH base from the upstream map: `0x420A40 + 4*gpc` and `0x420C38 + 4*gpc`, again for GPC0–5 on both cards. All 24 reads returned `0xBADF1100`, another absent-unit response. A simple `0x800000` to `0x400000` base translation therefore does not reveal a Turing counterpart.

### CMP170HX patch uses a Booter-mediated PLM write (2026-10-08)

The referenced CMP170HX patch guards its path to PCI IDs `0x20C2`/`0x2082`. It adds GA100 `RECONFIG_PLM` at `0x8200D8` to a table of protected registers, with target value `0xFFFFFFFF`. For each entry it refills the WPR signature memory with a post-BL timing payload, restores the saved WPR2 bounds at `0x1FA824/0x1FA828`, invokes `kgspExecuteBooterLoad_HAL` on the WPR metadata descriptor, and checks whether the target register reached the requested value (two attempts). The payload places `writeValue` at signature offset `0xF754` and `writeAddr` at `0xF76C`, with fixed markers and opcodes in the surrounding `0xF7xx` record. After opening PLM, the patch directly writes `0xFF` to `0x820A40 + 4*gpc` for eight GPCs, samples `0x820C38 + 4*gpc`, then restores stock signature data and repopulates WPR metadata.

This separates the method into two operations: get privileged register access through the signed Booter/WPR path, then write the architecture-specific SM override table. The stock 610.43.03 source has a TU102 `kgspExecuteBooterLoad_TU102` HAL and WPR signature metadata fields, but it does not contain this post-BL timing payload helper or GA100 `dmem.bin` format. The generic Booter route may be reusable; a Turing payload and its PLM/override addresses remain unidentified. The tested GA100 pair and its simple PGRAPH-base-shifted pair both read as absent on TU102, so there is no supported Turing write target yet. No Booter payload was run on the remote host.

A final read-only BAR0 check of the surrounding GA100 controls also returned absent-unit values on both cards: `0x8200D8` (`RECONFIG_PLM`) and `0x820350` (`OPT_GPC_DISABLE`) read `0xBADF5040`; their simple-base-shift candidates `0x4200D8` and `0x420350` read `0xBADF1100`. This rules out those direct GA100 protection/control addresses and the same-relative-offset guess on the current TU102 cards.

The local TU102 Booter archive has an offline extractor, but its notes say the signed secure payload after byte `0x100` is opaque in the archive and is not direct Falcon code input. Therefore the source confirms that TU102 has the generic Booter/WPR handoff, but does not prove that TU102 accepts the GA100 post-BL timing payload format.

### Stockflow FECS PLM is not the GA100 reconfiguration PLM (2026-10-08)

The proven `01-cmp50-stockflow.patch` Booter chain temporarily opens the FECS `FEATURE_OVERRIDE_PLM` at `0x409650`. Upstream envytools maps PGRAPH to BAR0 `0x400000`, its CTXCTL block to PGRAPH `+0x9000`, and `CTXCTL+0x658` (`0x409658`) to `FEATURE_OVERRIDE_ECC`, with fields such as `SM_LRF_OVERRIDE` and `SM_SHM_OVERRIDE`. This makes the stockflow PLM a different privilege domain from the GA100 `RECONFIG_PLM` at `0x8200D8`; it does not establish that Turing SM reconfiguration is writable through the FECS/ECC PLM.

An O_RDONLY snapshot of both CMP50HX cards read `0x409650=0xFFFFFF8F`, `0x409658=0x00888888`, and `0x40966C=0x8`. These values agree with the stockflow patch's saved FECS PLM and its feature-override context. No write was made. The verified Booter path can open this PLM for the PCIe override sequence, but the Turing PLM and register needed for SM reconfiguration remain unidentified.

The scope of `01-cmp50-stockflow.patch` is specific: its payload opens the FECS feature PLM and XP3G PLM, then the host RM writes PCIe `XP3G` overrides and link configuration. It proves the signed Booter/PLM route can authorize those PCIe writes on TU102; it does not prove those PLMs authorize a PGRAPH TPC reconfiguration write. The public PGRAPH map names `0x409658` as ECC feature override and contains no named SM/TPC reconfiguration override.

### Per-GPC Turing address-shape candidate for GA100 OVR (2026-10-08)

The geometry-based Turing candidates remain BAR0 `0x500000 + 0x8000*gpc + 0xD8` and `+0xA40`. Read-only values at `+0xD8` and `+0xA40` were zero for GPC0–4 on both cards; GPC5 returned absent-unit. The dense-table interpretation `0x500A40 + 4*gpc` read `0,0,0,0x10000,0,0` and does not match the fuse masks. The FUC6 images contain no absolute MMIO references to `0x500A40` or `0x500C38`; their bare `0xA40` values are DMEM scratch. No source yet identifies a Turing `+0xD8` PLM or `+0xA40` override, and neither address has been written.

## TU102 GPC topology register cross-check (read-only, 2026-10-08)

The upstream Nouveau TU102 path inherits `gf100_gr_oneinit()`: it reads the active GPC count from BAR0 `0x409604 & 0x1f`, each GPC's TPC count from `GPC_UNIT(gpc, 0x2608)`, and three PPC-to-TPC assignment masks from `GPC_UNIT(gpc, 0x0c30 + 4*ppc)`. `GPC_UNIT` is `0x500000 + 0x8000*gpc`; TU102 supports up to six GPCs and six TPCs per GPC. See [gf100.c](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/nouveau/nvkm/engine/gr/gf100.c), [gf100.h](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/nouveau/nvkm/engine/gr/gf100.h), and [tu102.c](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/nouveau/nvkm/engine/gr/tu102.c).

Read-only `O_RDONLY | O_SYNC` BAR0 mappings on both CMP50HX cards returned GPC count `5`; TPC-count words for GPC0–4 were `0x00040005, 0x00040005, 0x00040006, 0x00040006, 0x00040006`. Nouveau stores these in an 8-bit count field, yielding `5, 5, 6, 6, 6` or 28 TPCs. The PPC masks were `[1, 0xA, 0x14]` for GPC0–1 and `[9, 0x12, 0x24]` for GPC2–4; each row's mask population equals that GPC's TPC count. The two cards have different fuse words but identical live GPC/TPC/PPC topology. This confirms `GPC+0xC38` is PPC2's TPC assignment mask, not a TPC-reconfiguration status register; the earlier `+0xC38` status hypothesis is rejected.

The visible topology is five GPCs and 28 TPCs, consistent with the previously observed 56 SM. This leaves eight of TU102's 36 maximum TPC slots outside the current topology, but does not establish that all eight can be re-enabled. The remaining `+0xD8` and `+0xA40` address candidates are still unnamed and have no verified setter. All remote reads in this pass were read-only; no GPU register was written.

### Count-read chain and the RT-core analogy

The live count path is a reader. Nouveau's TU102 GR setup reads `0x409604` for GPC count, then reads each `GPC+0x2608` word and the three PPC-to-TPC masks. It uses those values to build the per-GPC TPC totals and GR topology. The register values observed on both CMP50HX cards yield five GPCs and 28 TPCs. Nouveau's TU102 setup selects the GV100 SM-ID helper; that helper has a TODO for `sm_per_tpc != 1`, so its `sm_nr` array is not evidence of the physical SM count by itself. The TPC totals and PPC masks are the useful parts of this comparison.

TU102 later calls `gf100_gr_init_num_tpc_per_gpc()`, which packs the already-read counts and writes them to the downstream PD/DS count registers `0x406028` and `0x405870`. In the inspected path, these writes consume the topology counts; they do not write the source count registers `0x409604` or `GPC+0x2608`.

The GSP RT-core getter follows a separate report chain: it reads OBJFUSE ID `0xFF00008E`; if clear, it reports zero. If set, it calls `KernelGraphics+0x9A8` for the cached active-TPC count and returns twice that count (or a vGPU partition multiplier). The count accessor reads key-24 cache field `+0x544`, which the TU102 topology builder sums from per-GPC values derived from selector `0x2608`. This explains the `2 * 28 = 56` RT-count result when the capability bit is set. It is still a capability/report calculation, not an RT or SM activation write; the separate RT-count patch can report `56` while RT execution remains unavailable.

The public `NV2080_CTRL_CMD_GR_GET_GFX_GPC_AND_TPC_INFO` payload returns a physical GPC mask and a total GFX TPC count, but its host handler in `open-gpu-kernel-modules/src/nvidia/src/kernel/gpu/gr/kernel_graphics.c` copies both from `KGRAPHICS_STATIC_INFO.floorsweepingMasks`. The public `GR_GET_TPC_MASK` handler copies the same cache's per-GPC mask. The SDK contract is in `open-gpu-kernel-modules/src/common/sdk/nvidia/inc/ctrl/ctrl2080/ctrl2080gr.h`. These controls expose the floor-swept report state; they do not write a topology register.

A fresh read-only capture of both cards found BAR0 `0x21168=0`, so the mapped RT fuse bit is clear and this GSP getter would return zero on this boot. The independent static `RT_CORE_COUNT=56` report from patch 02 does not change that fuse bit or prove RT execution.

The six raw TPC-disable rows also explain the five-GPC live count. BDF `03:00.0` has raw rows `[01,02,00,00,3f,00]`, which decode to active counts `[5,5,6,6,0,6]`; BDF `04:00.0` has `[3f,01,01,00,00,00]`, decoding to `[0,5,5,6,6,6]`. Each card has one fully disabled GPC row at a different index. Dropping that empty row leaves `[5,5,6,6,6]`, exactly the five live PGRAPH count words on both cards. The GSP also has an explicit read-side mapping stage: `kgraphicsExpandGpcMaskToIndexList_TU102_inferred` expands `GraphicsManager+0x3D0+4*selector` into set-bit indices, and `kgraphicsResolvePhysicalGpcId_TU102_inferred` maps a logical GPC ordinal to a physical index before the TPC-fuse callback runs. The resource-map routine at `0x5324680` is now named `graphicsManagerInitializeEngineGpcResourceMap_inferred`: its previous TU102-specific name overstated the evidence. Its GraphicsManager `+0x178` callback is statically an unsupported stub for TU102 HalVarIdx 37 (audit below), so it is not a proven normal TU102 map-init path. The separate helper `kgraphicsAddPhysicalGpcsToMask_TU102_inferred` checks the slot at `GraphicsManager+0x3F0+4*gpc`, stores the engine selector there, and ORs the physical GPC bit into `GraphicsManager+0x3D0+4*selector`; it only updates software state. The GSP topology-info object has separate bounds for GPC resource slots (`+0x0c`), logical GPC IDs (`+0x10`), and TPC capacity per GPC (`+0x14`). The older IDB label `numTpcs` at `+0x10` was wrong: that field bounds GPC IDs and forms the GPC mask. The starting mask and actual TU102 hardware map producer remain unresolved. The two-card values fit the dropped-row mapping, but do not prove it is the same mapping used by PGRAPH. Across each card, the raw fuses account for 8 missing TPCs: 6 in the empty GPC row plus one in each of two 5-TPC rows, matching the 16-SM gap if Turing exposes two SMs per TPC.

This supports treating `0x409604` and `GPC+0x2608` as hardware-supplied topology inputs until a different reader or earlier override is demonstrated. The open read paths show where counts are consumed, but do not identify what produces them or how they could safely change.

### TPC repair status is not a Turing setter (read-only, 2026-10-08)

The open RM build config contains `RMCFG_FEATURE_TPC_REPAIR=1` with the note “Support for TPC swapping in-field,” and the public ECC API only exposes a pending-status getter (`NV2080_CTRL_CMD_ECC_GET_REPAIR_STATUS`). NVIDIA documents the NVML repair-status query for Ampere or newer fully supported devices; both TU102 cards returned `N/A` for ECC fields in `nvidia-smi -q -d ECC`, with no repair-status field in `nvidia-smi -q`. This does not prove the TU102 silicon has no repair mechanism, but the open Turing source exposes no repair setter or path that enables fused-off TPCs. See the [NVML repair-status API](https://docs.nvidia.com/deploy/pdf/NVML_API_Reference_Guide.pdf).

### Public GR topology controls are cache reports

The public `NV2080_CTRL_CMD_GR_GET_GFX_GPC_AND_TPC_INFO` returns `physGfxGpcMask` and `numGfxTpc`; the open host handler copies both from `KGRAPHICS_STATIC_INFO.floorsweepingMasks`. `NV2080_CTRL_CMD_GR_GET_TPC_MASK` also returns the cached per-GPC mask. The SDK documentation calls these post-floor-sweep logical IDs. These GET controls expose the GSP/host topology report and do not write the PGRAPH count inputs. Source: `open-gpu-kernel-modules/src/nvidia/src/kernel/gpu/gr/kernel_graphics.c` and `open-gpu-kernel-modules/src/common/sdk/nvidia/inc/ctrl/ctrl2080/ctrl2080gr.h`.

### GPCCS topology-record readback check (read-only, 2026-10-08)

Using `O_RDONLY | O_SYNC` and `mmap.ACCESS_READ` on BAR0 `resource0`, I read the candidate GPCCS records on both cards. Direct BAR0 `0x20500` and `0x409418` were zero on both. For every live PGRAPH GPC0–4 on both cards, BAR0 `0x501D20 + 0x8000*gpc` read `0x3F`, and BAR0 `0x501D78 + 0x8000*gpc` read `0x003F0000` (bits 16–21 = `0x3F`). This stayed constant despite different OBJFUSE masks: GPU BDF `03:00.0` has a fully disabled raw-fuse GPC4 (`0x3F`), while BDF `04:00.0` has a fully disabled GPC0 (`0x3F`). In this capture, these direct BAR0 readbacks do not match the active-TPC masks and cannot be treated as an SM-unlock control. Earlier saved boots returned absent-unit-shaped values at some of these offsets, so the direct BAR0 view is state-dependent and does not resolve whether GPCCS internal I/O reaches the same target. The GPCCS internal `I/O[0x20500]` mapping and write-target view remain unresolved; no GPU write was made.

The same capture read `0x409604=0x0A050005` (low five bits: five GPCs) and `GPC+0x2608` low-byte TPC counts `[5,5,6,6,6]` on both cards. The six OBJFUSE rows decode to active-TPC counts `[5,5,6,6,0,6]` on BDF `03:00.0` and `[0,5,5,6,6,6]` on BDF `04:00.0`; after removing each card's empty row, these match the five PGRAPH count words exactly. This supports the view that the live count registers describe the fuse-swept topology. The traced Nouveau and GSP paths read and cache these values; the producer of the source count registers remains unknown, so a hidden earlier setup write has not been ruled out.

### GSP selector `0x2608` provider trace

The GSP call at `kgraphicsQueryPerGpcTopologyWord_0x2608_inferred` passes `{1, gpcId}` to `kgraphicsResolveSubresourcePath_inferred`, which starts from `Graphics+0x11B0`, walks the software child-resource tree, and returns a per-GPC view. The resolver does not touch BAR0. The view's typed read falls back to its BAR0-backed range at `0x502608 + 0x8000*gpcId` when no handler supplies a value. Thus the selector read has a concrete hardware source, though a runtime read hook could still intercept it.

The key-24 builder caches selector-result bits 0–4 as one per-GPC count; a separate callback accepts bits 5–9 as another count only when bit 26 is set. The complete GSP selector return has not been instrumented separately, but direct read-only BAR0 fallback values were captured and their low fields match the active fuse counts. Local GR SDK/source files publish no schema for the high fields, and local register-map headers have no Turing GPC definition for `+0x2608`. The exact FECS IMEM does contain literal reads of `0x409604` at `0x70CA`, `0x70DD`, and `0x7147`; it masks the low five bits into the `DMEM[0x12F8]` GPC loop bound and stores upper fields separately. FECS routine `0x895` reads `0x502608 + 0x8000*gpc`, while the traced FECS/GSP paths contain no write to the `0x409604` or per-GPC TPC-count inputs. The GPCCS disassemblies contain 29 write-target references to `0x409418` in both TU102 and TU116, with no direct literal IORD; the one-hot GPC registration/status interpretation remains unproved. These literal searches cannot rule out table-driven or earlier reset-time writes.

### Selector `0x2608` resource-view backend (IDA trace, 2026-10-08)

The selector path is now traced through its accessor. `kgraphicsBuildSubresourceChildren_inferred` allocates `0xE8`-byte resource nodes plus a sentinel. `gpuResourceTreeCreateViewObject_inferred` embeds a view object in each node; the interface pointer at node `+0x50` uses vtable `off_4034390`. Its `+0x28` slot is adjustor thunk `gpuResourceTreeRead32AdjustorThunk_inferred`, which forwards to `gpuResourceTreeRead32_inferred`, then `gpuResourceTreeReadTyped_inferred` with width 32.

The typed getter computes `key = view[0x7C] + selector`. It first checks registered read handlers through `gpuResourceTreeDispatchReadHooks_inferred`; if none supplies a value, it reads a dword from the backing table at `view[0x70] + 4*((key-view[0x78])/4)`, then runs fallback handling. `gpuResourceTreeConfigureView_inferred` inherits the shared access context and backing table from the parent and sets the child range. No function in this path reads BAR0 directly.

`kgraphicsInitializeTopologyResourceRoots_inferred` prepares the roots at `Graphics+0x11B0` and `Graphics+0x1298`. `kgraphicsInitializeResourceRoot_inferred` calls the TU102 Graphics HAL callback at `+0x790` to populate a root, then registers the root with the shared handler manager when enabled. The view fallback is BAR0-backed at the corresponding GPC-local address; access hooks can still intercept reads.

### Read-only selector `0x2608` values match compact logical GPC counts (2026-10-08)

Using `resource0` through an `O_RDONLY` mapping on the remote CMP50HX host, I read `0x502608 + 0x8000*gpc` for both BDFs and also read the physical OBJFUSE words. Logical GPC slots 0..4 returned packed values `0x00040005, 0x00040005, 0x00040006, 0x00040006, 0x00040006` on both cards; slot 5 returned `0xBADF2025`. The low five bits are `[5,5,6,6,6]`.

The physical fuse masks are already listed above: BDF `03:00.0` drops physical GPC4, and BDF `04:00.0` drops physical GPC0. Compacting the remaining physical GPCs gives logical counts `[5,5,6,6,6]` on each card, matching the selector's low five bits. This supports `0x2608` as a logical-GPC slot-count source in this boot. It does not show a writer that restores fused-off TPCs, and the selector's high bits remain unexplained.

### Generic resource-view write hook (IDA trace, 2026-10-08)

The same resource-view class has 32-bit and narrower setters. Its primary vtable slots `+0xA0`, `+0xA8`, and `+0xB0` enter `sub_51E92A8` with widths 8, 16, and 32; the helper rejects 8/16-bit writes and, for width 32, dispatches write hooks before updating the backing word table.

`gpuResourceTreeAttachWideRangeWriteHook_inferred` registers a route-0/0 hook over keys `0..0xFFFFFF`. Its 32-bit write callback, `gpuResourceTreeSerialize32BitWrite_inferred`, serializes event 33 plus the key and value into a command buffer. The GSP callback path has no immediate BAR0 store. A GPCCS dispatch case for matching opcode `0x21` is now identified below, but its connection to this exact cached buffer is not proven. That handler submits a one-hot GPC bit to fixed I/O `0x409418`; this is a possible GPC registration/state path, not a verified TPC/SM unlock control.

The resource view's `+0xB0` interface method is the 32-bit setter; its sibling `+0xA0/+0xA8` setters reject 8/16-bit writes in the shared implementation. The registered wide-range hook has no read callback. The matching GPCCS handler appears to mark a GPC bit at fixed I/O `0x409418`, but no trace yet proves that this handler consumes the ResourceTree buffer, and it does not identify a TPC-mask setter.

### Per-GPC topology init brackets a resource write hook (IDA, 2026-10-08)

`kgraphicsBuildGpcTpcPeTopology_inferred` (`0x524D7B0`), called from the key-24 topology builder, processes the per-GPC/PE/TPC map and calls through `OBJGPU+0x1E08` method slot `+0xAA8`. It then calls `kgraphicsRunPerGpcResourceInitHook_inferred` with the current GPC ID. That helper attaches the route-0/0 resource hook over `0..0xFFFFFF`, invokes the same `+0xAA8` method with the GPU, owner object, and GPC ID, then removes the hook.

This ties the event-33 write serializer to a per-GPC graphics initialization path. The TU102 `+0xAA8` implementation is now resolved through the MemorySystem HAL table; it builds per-GPC resource records and updates a software resource bitmap. The event-buffer consumer remains unresolved, and this path is not yet evidence that a physical TPC-enable register is written.

The earlier byte-level scan missed the table's RISC-V address formation. A scoped listing search in `memorySystemInitializeHalMethodTablePart2_inferred` found four direct stores to `pMemorySystem+0xAA8`: `0x5B69264`, `0x5B6982C`, `0x5B699A0`, and `0x5B6BA2C`. The callback slot is selected from the GPU HAL variant index during MemorySystem initialization.

### TU102 MemorySystem per-GPC callback resolved (IDA and 610.43.03 source, 2026-10-08)

The MemorySystem constructor resolves `GpuHalspecOwner` class ID `0x74BC71` and `RmHalspecOwner` class ID `0x34A6D6`. Their generated layouts embed `ChipHal` and `RmVariantHal` at offset `+0x10`, where each has `__nvoc_HalVarIdx`. The 610.43.03 generated chip map assigns TU102 (`arch=0x16`, `impl=2`) index `37`.

`memorySystemInitializeHalMethodTablePart2_inferred` fills slots 334..433; slot 341 is byte offset `+0xAA8`. For TU102, `37 >> 5 == 1` and `37 & 0x1f == 5`. The `(0x7e0 >> 5) & 1` branch installs `0x506F114` at store PC `0x5B699A0`; that entry is now named `memorySystemInitializePerGpcResources_inferred`.

The callback at `+0xAA8` for TU102 (`HalVarIdx=37`) is `0x506F114`. The topology builder calls it once before capture and again under the ResourceTree hook; the second call passes `(pGpu, pMemorySystem, gpcId)`. It calls MemorySystem slot `+0xB40` with flag `1`. The Turing slot target is `0x506ED74`, which builds per-GPC resource records from `unk_40AAA70`, dispatches each record through slot `+0xAC8`, then clears low bits in the per-GPC bitmap at `MemorySystem + 0x1098 + 32*gpc`.

### MemorySystem per-GPC software bitmap (IDA follow-up, 2026-10-08)

The IDB now has a partial `MemorySystem` prefix type: callback slot `+0xAA8` and eight 32-byte per-GPC rows beginning at `+0x1098`. The row's first 64-bit field is named `resourceCandidateBitmap_inferred`.

`memorySystemFindFirstSetPerGpcResourceBit_inferred` reads this bitmap and returns the index of its lowest set bit. If the bitmap is zero, it calls slot `+0xB28`; the TU102 table target returns `31`. `memorySystemPrepareGpcResourceBitmap_inferred` checks bits above the base resource count and dispatches selected resource indices. `memorySystemInitializePerGpcResourceBitmap_inferred` uses a descriptor count and clears a low-bit range from the bitmap after building resource records.

These paths treat `+0x1098` as software resource-selection state. The evidence does not show that it equals the physical TPC fuse mask, nor that it enables SMs.

The initializer is `kgraphicsInitializeMemorySystemPerGpcResourceBitmap_inferred` (`0x5326958`). For each selected GPC, it reads a 32-byte row from `pGpcTopologyRows`; the row's field at `+8` is checked against a MemorySystem capability value. It also compares that count with the popcount of the corresponding `GraphicsManagerGpcEngineMaskState_TU102_inferred.gpcMaskByEngineSelector` entry. `kgraphicsAddPhysicalGpcsToMask_TU102_inferred` ORs physical GPC IDs into those per-selector masks, and `kgraphicsExpandGpcMaskToIndexList_TU102_inferred` expands them back to physical IDs. The TU102 `+0xB28` table method returns a resource-index limit of `31`, while `baseResourceCount` is read from MemorySystem `+0x1330`. One path seeds bits from `baseResourceCount+1` through `maxResourceIndex-1`; another derives a contiguous range from the row count and an EngineState callback. It initializes per-GPC bookkeeping at `+0x1098+32*gpc` and `+0x10A0+32*gpc`. This is software GPC/resource mapping; this initializer does not read or write the OBJFUSE TPC mask.

Later, the TU102 `+0xAA8` callback calls the `+0xB40` resource initializer. That method sets the base resource count to `3`, processes three 0x24-byte templates from `unk_40AAA70` through slot `+0xAC8`, and clears low candidate bits as records are consumed. `memorySystemFindFirstSetPerGpcResourceBit_inferred` returns the lowest remaining bit; `memorySystemPrepareGpcResourceBitmap_inferred` uses set bits above the base count to dispatch resource-index work. This confirms `+0x1098` is a software resource-selection bitmap, not an SM-enable mask. The next useful traces are the input row source and the event-33 consumer's GPU register effects.

### Per-GPC callback owner class (local source and IDA, 2026-10-08)

`rmClassToEngineDescriptor_inferred` at `0x51E1D24` maps class-ID high field `0x174E21` to `OBJGPU[961]`, byte offset `+0x1E08`. The 610.43.03 generated engine header identifies `0x174E21` as the `MemorySystem` class, and the GPU child list declares it as the singleton `pMemorySystem`. `KernelMemorySystem` is a separate class (`0x7FAFF1` in that source tree), so the earlier `KernelGraphicsManager` hypothesis is withdrawn. The `+0xAA8` method belongs to the private GSP MemorySystem object; no public method table for that class is present in the local source.

### Per-GPC callback write-buffer path (IDA follow-up, 2026-10-08)

`kgraphicsRunPerGpcResourceInitHook_inferred` (`0x52D39A8`) attaches a ResourceTree write hook over keys `0..0xFFFFFF`, then calls an indirect method at `OBJGPU+0x1E08+0xAA8` with the current GPC id. The callback's 32-bit writes are captured as opcode-33 records containing the key and value. After it returns, the wrapper appends event 22 to close the record stream.

The wrapper then calls `gpuResourceTreeSyncWriteBufferCache_inferred` (`0x565887C`) with entryIndex 0 and cacheMode 1. That function compares the captured words with an existing mapped memory object and copies them with `gpuResourceTreeCopyWriteWordsToMemory_inferred` (`0x57F01E4`) when they differ. These GSP functions only serialize, compare, and copy software buffers; they do not directly write BAR0.

### Candidate GPCCS opcode match for event-33 records (local exact 610.43.03 firmware, 2026-10-09)

The later GSP resource-set path maps buffer slots through `kgraphicsPrepareResourceMemoryMapping_inferred`. HAL methods 49/50 are FECS methods `0x31/0x32`: method `0x31` stores page/mode in FECS DMEM `0x1490`, and method `0x32` stores the per-GPC address in DMEM `0x1494` and forwards it to GPCCS method `0x32`. GPCCS handler `0x29E4` saves that address in DMEM `0xB4C`. GPCCS methods `0x33` and `0x34` share handler `0x2A2B`, which forwards the pointer through I/O `0x28100` and `0x28E00` before per-GPC setup. The GPCCS method path uses fixed DMEM context lists; its linkage to the GSP event-33 buffer remains unproved. The captured stream is cached with entryIndex 0 and cacheMode 1, which selects row 0 at byte offset 32 in the 32-byte slot layout. The known `sub_525E628` mapping calls use resourceSetId 0 with a slot expression `field + 2` (and sets 2 and 20), so they do not target row 0/slot 1 by those indices. A different consumer for that cached slot remains unknown.

The GPCCS command parser distinguishes method IDs `0x33/0x34` from event 33 decimal (`0x21`). Its dispatch branch at IMEM `0x2CDD` routes opcode `0x21` to `0x2DAC`, matching the GSP encoder's event byte. This is only an opcode match: no dataflow yet proves that handler consumes the cached ResourceTree event stream, and the fixed GPCCS context-list path at `0x2A2B` remains separately described above. In the candidate `0x2DAC` handler, DMEM `0xAA4` is used as the GPC ID elsewhere to form `0x501D20 + (gpcId << 15)`. The handler stores incoming `r11` at DMEM `0x24`, forms `1 << DMEM[0xAA4]`, and calls helper `0x337` with fixed I/O target `0x409418`. That looks like one-hot per-GPC registration/status state, not a per-TPC mask or a generic write to the serialized absolute key. The saved word, register role, and any enable effect remain unknown. Opcode `0x16` (event 22 decimal) routes to `0x2DE0`, matching the stream's close-record value, but the buffer link and exact operation are unproven. The exact local TU116 disassembly matches the TU102 `0x2CDD..0x2F22` instruction window byte-for-byte, so this is shared Turing code, not a CMP50HX-specific hook. In the shared setup tail, GPCCS sends `0x3F` to `0x501D20 + (gpcId << 15)` at `0x2B42..0x2B58`, then `1 << gpcId` to `0x409418` at `0x2B62..0x2B6F`; this order may mark GPC setup completion, but that meaning is not proven.

A read-only `mmap.ACCESS_READ` BAR0 snapshot on `192.168.1.224` (2026-10-09) returned host BAR0 `0x409418=0` on both BDFs `03:00.0` and `04:00.0`; `0x409604=0x0A050005` on both, reporting five active GPCs. The GPCCS I/O-to-host-BAR0 alias for `0x409418` is not proven, so the zero host read does not show whether the GPCCS write persists or takes effect. The GPC-indexed write leaves `0x409418` as a possible GPC registration/status mask, but no evidence shows that setting bit 5 activates the disabled GPC. TU102 and TU116 disassemblies each contain 29 static references to `0x409418` at matching PCs and no direct literal `IORD` of that address; the meaning remains undocumented. The FECS startup path separately reads `0x409604` and each `GPC+0x2608` to build topology; neither local FECS nor GPCCS disassembly has a direct literal IORD of `0x409418`. This one-hot write follows per-GPC setup and cannot account for the already-read five-GPC count. Earlier host BAR0 reads of `0x501D20 + 0x8000*gpc` were `0x3F`, matching GPCCS's fixed per-GPC write. In contrast, `0x409418` reads zero; that fits a write-only/handshake role or a different I/O mapping, but neither behavior is confirmed.

The later resource-cache path (`0x565862C`) calls `kgraphicsPrepareResourceMemoryMapping_inferred` (`0x52D3D7C`) for a resource-set/slot entry. It queries the required buffer size, allocates/maps storage, then calls Graphics HAL slot `+0xFB0` with a memory page index, resource mode, and slot-record pointer. Exact offline HAL execution resolves this slot to `graphicsProgramResourceBufferMethods49And50_TU102_inferred` (`0x52C76D0`). It programs FECS methods `0x31/0x32` with the mapped address/mode and a slot-record address field. The address handoff is now traced; the `0x409418` resource-bit meaning and any TPC/SM effect remain unresolved.

`gpuGetGraphicsObject_inferred` (`0x51E8870`) selects per-GR object pointers from `OBJGPU+0x1F08+8*index`; the per-GPC callback owner at `OBJGPU+0x1E08` is the separate MemorySystem child. For TU102, its `+0xAA8` slot resolves to `memorySystemInitializePerGpcResources_inferred` (`0x506F114`). The exact GPCCS dispatcher contains a matching event-opcode `0x21` handler at `0x2DAC` that submits a one-hot GPC bit to `0x409418`, but the link from this callback's cached event stream to that handler remains unproved. The register semantics and any TPC/SM effect remain unknown.

The root callback at `Graphics+0x790` is now resolved by exact HAL execution to `graphicsInitializeRegisterViewRanges_TU102_inferred` (`0x528F9F4`). It initializes register range records at `Graphics+0x1380`; the body uses only the first two arguments and ignores the extra root/mode arguments supplied by the caller. The root uses BAR0 base `0x400000`, size `0x200000`; resource kind 1 adds GPC-relative base `0x100000` and stride `0x8000`. Combined with the OBJGPU BAR0-backed parent, the unconsumed selector-`0x2608` read addresses BAR0 `0x502608 + 0x8000*gpcId`. Runtime access hooks can still intercept this read.

The Graphics HAL binder also writes several functions at its own object `+0xAA8` slot. One candidate, now named `graphicsWriteNibbleAtOffset10C_inferred` (`0x5291CF0`), stores `value & 0xF` at its third argument `+0x10C`; it has a four-argument ABI. That does not match the observed three-argument indirect call through `(OBJGPU+0x1E08)+0xAA8`, whose third argument is the numeric GPC id. I recorded this as a rejected same-offset match in IDA rather than identifying the callback by offset alone.

### TPC partition controls are per-context allocation (local source/IDA audit, 2026-10-08)

The apparent `SET_TPC_PARTITION_MODE` path is scoped to a TSG/context. Its inputs are the channel-group handle, partition mode, `bEnableAllTpcs`, and GR route info; the GSP handler updates per-context partition state. The separate `NV9067_CTRL_CMD_SET_TPC_PARTITION_TABLE` documents `numUsedTpc` and a `tpcList` for a subcontext. These controls assign the GPU's enabled TPCs to contexts; neither interface is a per-GPC fuse/reconfiguration mask, and the traced handlers contain no physical TPC-enable write.

### FUB entry correction and GraphicsManager map callback (local audit, 2026-10-08)

An incoming-reference audit over every instruction in the OBJFUSE initializer found that `0x519B7F0` is the next function's true entry. Its first instruction reads the RMRunFub-derived enable flag at `OBJFUSE+0x318`; IDA had placed it at the end of the descriptor initializer and started the next function four bytes late. The initializer now ends at `0x519B7F0`, and `objfuseExecuteFubRequestUnsupported_inferred` starts there. The corrected two-argument method returns an error or `NV_ERR_NOT_SUPPORTED` and contains no TPC write. Its caller at `0x519B92C` is named `objfuseQueryFubResult_inferred`. A whole-range incoming-reference check also found no entry or interior references to `objfuseInitializeFubAccessSizeFlags_inferred` (`0x518CE4C`); normal descriptor initialization remains unproved.

Offline execution of the GraphicsManager method-table binder (`0x5B8F8A8`) with GPU HalVarIdx 37 installs slot `+0x178 = 0x59508E8` at PC `0x5B903B4`. That target is a constant status-86 stub, now named `graphicsManagerPhysicalGpcResourceMapUnsupported_stub`. The constructor subsequently calls `graphicsManagerInitializeHalFeatureFlags_inferred` (`0x5963484`); its stores are feature bytes at `+0x50` and `+0x2B9..+0x2D5`, and the final `+0x178` method remains unchanged. Thus the callback reached by the resource-map routine at `0x532480C` supplies no TU102 topology override. Reproducible offline artifact: `.analysis-tmp/trace_graphics_manager_hal37.py`; GSP ELF SHA-256 `c10c2866e360154e822087957bc4269168e44f8d45922110e67fd751355806f9`.

The pristine 610.43.03 SDK explicitly states that non-MIG `floorsweepingMasks.tpcMask[]` uses physical GPC IDs, while `tpcCount[]` always uses logical IDs (`ctrl2080internal.h:304,310`). `GET_GLOBAL_SM_ORDER` also documents compact logical GPC/TPC IDs after floorsweeping (`ctrl2080gr.h:1153`). The current local 610.57.04 source has the same schema. This corroborates the earlier dropped-empty-row model and requires a physical/logical mapping before comparing same-index fuse words, cached counts, or MMIO windows. It supplies no enable mechanism. A full 16-SM recovery would need the six TPCs in the disabled physical GPC plus the two single disabled TPCs, together with the corresponding hardware mapping and initialization.

All work in this audit was local. No remote GPU read, write, workload, module operation, or reboot was performed.

### Graphics register-view provider and HAL call order (local audit, 2026-10-08)

The existing `../tools/cmp50/trace_tu102_kgraphics_hal.py` skipped known nested binder calls and replayed the binders after the main binder returned. It now decodes the known binder ranges together, follows their calls with the same registers/stack, and runs only the root binder. This preserves actual store order. Rechecking HalVarIdx 37 / RM index 3 leaves all seven previously watched callback values unchanged. The corrected root trace takes 3179 instructions; `.analysis-tmp/trace_graphics_resource_callbacks.py` reproduces the relevant private callback selections.

`Graphics+0x790` is `0x528F9F4`, which writes static register-view descriptors rather than SM-enable state. Descriptor 0 supplies root `0x400000/0x200000`; descriptor 1 supplies GPC `0x100000/0x8000`; descriptor 2 supplies TPC `0x4000/0x800`. `kgraphicsBuildSubresourceChildren_inferred` creates BAR0-backed child views from those records. The third descriptor word is a signed broadcast ordinal, not a capacity: GPC ordinal `-29` produces GR-relative broadcast offset `0x18000`, and TPC ordinal `-5` produces GPC-relative broadcast offset `0x1800`. The local variable was corrected to `broadcastResourceOrdinal` in IDA.

The selector-`0x2608` path therefore has a concrete BAR0 fallback address, `0x400000 + 0x100000 + 0x8000*gpcId + 0x2608`. Its read postprocessor at `0x51E959C` handles all-ones/`0xBADxxxxx` error responses and leaves ordinary 32-bit values unchanged; it supplies no count override. The remaining uncertainty is runtime read-hook interception and which hardware initialization path creates the active topology, rather than an unknown software backing table.

`Graphics+0xFB0` is `0x52C76D0`. It clears FECS mailbox 0, then sends method 49 with method data `1` and the packed page index/mode in mailbox 4. It waits for mailbox 0 to equal `1`, then sends method 50 with method data `1` and `slotRecord+8 >> 8` in mailbox 4. The mailbox value is separate from the method-data register. The firmware address setup is traced below; the link to serialized register-write records still needs proof.

### FECS/GPCCS resource-buffer address protocol (local audit, 2026-10-08)

The sender at `0x5260428` is now `graphicsSendFecsMethodWithMailbox_inferred`. It optionally writes the mailbox value to GR-relative `0x9800 + 4*index`, writes method data to `0x9500`, and pushes the low 12 method-ID bits to `0x9504`. Under the resolved GR root, these are BAR0 `0x409800 + 4*index`, `0x409500`, and `0x409504`. The wait helper at `0x5231634` and compare helper at `0x5255D5C` now have names and parameter roles for FECS mailbox polling.

The exact TU102 FECS IMEM dispatch maps method `0x31` to `0x6352` via `0x6E60`. This handler reads mailbox 4 through `I/O[0x20400]`, stores it in `DMEM[0x1490]` when method-data bit 0 is set, and writes completion mailbox 0 to `1`. Method `0x32` reaches `0x638C` via `0x6E6A`, saves its mailbox value at `DMEM[0x1494]`, and iterates the existing GPC count at `DMEM[0x12F8]`. It writes each GPC buffer address to `0x502810 + 0x8000*gpc`, writes method data `1` to `0x502500 + 0x8000*gpc`, and pushes GPCCS method `0x32` through `0x502504 + 0x8000*gpc`. The per-GPC address increment comes from `DMEM[0x1488] >> 8`.

GPCCS dispatch at `0x2CC7` routes `0x32` through `0x2EBD` to `0x29E4`. It reads mailbox 4, stores the pointer in `DMEM[0xB4C]`, and acknowledges its GPC bit through BAR0 `0x409418`. This handler configures an address; it does not replay a register list or change a TPC mask. Separate GPCCS methods `0x33` and `0x34` reach the list/context path at `0x2A2B` with mode `1` and `2`. That path uses the stored address, existing TPC count at `DMEM[0xAA8]`, register-list descriptors, and the context engine command/data ports `0x1C400..0x1C800`. Its relationship to the GSP event-33 write stream is still unproved. A direct-call audit of the GSP FECS sender found no literal `0x33`/`0x34` invocation among its 36 caller functions; indirect/other send paths remain possible.

The new trace gives a concrete firmware consumer for the buffer addresses and closes the earlier ambiguity between method data and mailbox payload. It supplies no value or register that activates the missing TPCs. Source artifacts are the exact FECS/GPCCS disassemblies in `../decompil/tu102-netlist-0x18/`; this pass made no remote access or GPU write.

### Resource event stream versus GPCCS context lists (local audit, 2026-10-08)

The GSP event-33 encoder appends an opcode byte `33` and address/value word pairs, with a word count in header byte 2. This is decimal opcode `33` (`0x21`), distinct from FECS/GPCCS method `0x33` (decimal `51`). No direct GSP FECS-sender caller was found that issues literal method `0x33` or `0x34`. Matching these numbers does not establish a consumer for the captured event stream. The exact GPCCS mailbox dispatcher does route opcode `0x21` to handler `0x2DAC`, but no dataflow yet ties that handler's input to this ResourceTree buffer.

FECS methods `0x33` and `0x34` select mode 1 and 2 in the shared routine at `0x6436`. It reads the stored buffer-address fields and configures its context engine. GPCCS methods `0x33` and `0x34` likewise select modes 1 and 2 at `0x2A2B`, then submit fixed DMEM register-list words to the context engine through `I/O[0x1C800]`. For TPC lists, the target mask is derived from the existing `DMEM[0xAA8]` count; the code does not increase that count or instantiate another GPC.

The exact GPCCS DMEM has adjacent lists: GPC `0x438` with 47 words (count at `0x630`), TPC `0x4F4` with 71 words (count at `0x634`), and PPC `0x610` with 7 words (count at `0x638`). An inferred low-26-bit aligned offset/high-6-bit burst-count-minus-one decode matches contiguous register runs, e.g. `0x7C000090` describes 32 words beginning at relative `0x90`. Under this interpretation the GPC list covers `+0xD8`, while none of these three lists covers `+0xA40`, `+0xC30/+0xC34/+0xC38`, or `+0x2608`. This is an inferred command schema, not a verified hardware-field definition. It places the `+0xD8` candidate within ordinary context state and gives no topology-enable evidence. Reproducible artifact: `.analysis-tmp/decode_gpccs_context_lists.py`.

The captured GSP event format and the fixed GPCCS list format are different. Although a matching GPCCS opcode `0x21` handler is known, its input pointer has not been tied to the GSP cache, so their dataflow connection remains unproved. Buffer-address setup alone cannot support a patch that clears fuse-disable bits or enables the missing eight TPCs. The next target is the hardware topology setup before context state is loaded, plus the pointer path that would connect the cached event stream to an interpreter.

### GPCCS reads the hardware per-GPC TPC count (local, read-only, 2026-10-08)

The exact TU102 GPCCS IMEM at `../decompil/tu102-netlist-0x18/gpccs_imem_exact_610.43.03.dis:0xF66` reads internal Falcon I/O register `0x18600`, masks it to five bits, and stores it as `DMEM[0xAA4]` (current GPC id). It then reads internal I/O register `0x18200`, masks it to five bits, and stores that value as `DMEM[0xAA8]` (the per-GPC TPC/ZCULL count used by later context-list setup). The hardware-documentation register table labels `0x18200` `GPC_UNITS` / TPC-ZCULL count and `0x18600` `GPCID` ([Envytools hardware documentation](https://envytools.readthedocs.io/_/downloads/en/latest/pdf/)). These are GPCCS I/O-space addresses, not host BAR0 offsets; a direct host read of BAR0 `0x18200` is not the same access.

This independently supports the PGRAPH selector result: its low five bits at `GPC+0x2608` match the active fuse-derived TPC counts after omitting each card's fully disabled physical GPC (`[5,5,6,6,6]` on logical GPC0..4 for both cards). The GPCCS code consumes the count already reported by hardware; it does not derive a larger count or write that input. A literal search of the exact FECS/GPCCS IMEM disassemblies finds only the GPCCS read of internal I/O `0x18200`, with no literal write to it, no `0x2608` reference, and no Turing counterpart to the GA100 `0x820A40` sequence. This excludes direct-literal writes in those images, not table-driven or earlier reset logic.

Current read-only evidence therefore supports a hardware-provided topology count that software copies into its caches and context state. It still does not prove that the count register is physically write-protected or that an earlier reset-time override cannot exist. No candidate write was found, and no remote access or hardware test was performed in this pass.

### MemorySystem per-GPC callback table (offline IDA trace, 2026-10-08)

I executed the TU102 `MemorySystem` HAL table extension with `GpuHalVarIdx=37` using a local RISC-V instruction trace. Reproducible output is `.analysis-tmp/trace_memory_system_hal37.py` (662 instructions). It resolves the per-GPC method targets as follows:

| MemorySystem slot | Target | Role recovered in IDA |
| --- | --- | --- |
| `+0xAA8` | `0x506F114` | Per-GPC initialization dispatcher |
| `+0xAC0` | `0x506FB14` | Resource descriptor callback |
| `+0xAC8` | `0x506FDA4` | Resource descriptor callback |
| `+0xAE8` | `0x5064A24` | Per-GPC resource bitmap preparation |
| `+0xB40` | `0x506ED74` | Resource bitmap/template initialization |
| `+0xB48` | `0x5063C50` | Two-entry resource template setup |
| `+0xB50` | `0x50641D0` | Three-entry resource template setup |
| `+0xB58` | `0x506EB44` | Resource request processing |
| `+0xB60` | `0x5063E20` | Existing resource-record dispatch |
| `+0xB68` | `0x50643A0` | Existing resource-record dispatch |

The `+0xB40`, `+0xB48`, and `+0xB50` callbacks copy small resource templates and update per-GPC counters/records. The `+0xB60` and `+0xB68` callbacks walk existing records and call `+0xAC0`/`+0xAC8` for present entries. The raw templates at `unk_40AAA60`, `unk_40AA9B8`, and `unk_40AAA70` contain small flags/count-like fields and `1.0` values, not PGRAPH register offsets. The recovered callback bodies contain no direct BAR0 write or TPC-enable value. These methods explain the software resource bookkeeping around the event-33 capture, but do not identify a hardware consumer for the serialized stream.

IDA had merged several HAL table targets into oversized function ranges. I split the confirmed entrypoints, added names and parameter types for the callback slots above, and saved the IDB. This fixes the local function map; it does not change the GSP binary or GPU state.

The 610.43.03 source/header search across Open RM finds the TPC reconfiguration-mask GET controls but no TU102 reconfiguration setter or `RECONFIG_PLM`/`RECONFIG_OVR` path. The upstream [GA100 commit `6c442eeb`](https://github.com/amoghmunikote/cmpunlocker/commit/6c442eeb6448b97c803e72b61da344a39e0a26ab) opens `RECONFIG_PLM` (`0x008200D8`), reads `OPT_GPC_DISABLE` (`0x00820350`), writes `0xFF` to `0x00820A40 + 4*gpc`, and reads status at `0x00820C38 + 4*gpc` for eight GPCs. No matching literal or callback sequence appears in the exact TU102 GSP/FECS/GPCCS images. This keeps that method GA100-specific until a Turing register and timing path is found.

The count still looks hardware-provided: the GSP selector reads the per-GPC PGRAPH count, and GPCCS copies its internal TPC/ZCULL count into context state. An earlier reset-time or table-driven write remains possible. No SM-unlock patch is ready for a hardware test.

### Read-only check of GA100 reconfiguration addresses on TU102 (2026-10-08)

Using SSH, I opened each card's BAR0 `resource0` with `O_RDONLY | O_SYNC` and `mmap.ACCESS_READ`; no write was issued. On both BDFs `0000:03:00.0` and `0000:04:00.0`, global offsets `0x008200D8`, `0x00820350`, `0x00820A40..0x00820A5C`, and `0x00820C38..0x00820C54` all returned the absent-window value `0xBADF5040`. These are the same global addresses that the GA100 patch reads/writes through `GPU_REG_RD32/WR32`, so that direct register path is not present in the TU102 BAR0 view.

The distinct GPC-local addresses `0x500000 + 0x8000*gpc + 0xA40` returned zero for live GPC0..4 on both cards and `0xBADF2025` for absent GPC5. This proves the local address is readable, but its meaning and any override value remain unknown. GPC-local `+0xC38` returned `[0x14,0x14,0x24,0x24,0x24]` for GPC0..4; it is a PPC-to-TPC assignment mask in the Nouveau TU102 path, not a reconfiguration status register. The existing `GPC+0x2608` values again returned low counts `[5,5,6,6,6]`.

This read rules out a direct BAR0 port of the GA100 global register addresses. It does not rule out a separate Turing-specific aperture or a reset-time table write to a different register. The local `GPC+0xA40` value is only a new lead; no write to it is justified by this read, and no hardware test is ready.

The `GPC+0xC38` interpretation follows Nouveau's Turing-compatible per-GPC topology setup in [`gf100.c`](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/nouveau/nvkm/engine/gr/gf100.c), which reads the three PPC-to-TPC assignment masks at `GPC+0xC30/+0xC34/+0xC38`. This is why the `0x14/0x24` values must not be read as the GA100 reconfiguration status.

The exact GPCCS literal search has one `0xA40` hit at IMEM `0x2BD7`: it stores zero to `D[0xA40]` after reading DMEM counters `0xAF4/0xAF8`. The instruction is a DMEM `st`, not an I/O write; it is unrelated to BAR0 `GPC+0xA40`. Its exact scratch-field purpose is still unknown.

### FECS reads the GPC count before building per-GPC state (local firmware plus live read, 2026-10-08)

A fresh read-only BAR0 snapshot on both cards returned `0x409604 = 0x0A050005`; the low five bits are five live GPCs. The exact FECS IMEM reads this same register at PCs `0x70CA`, `0x70DD`, and `0x7147` through helper `0x88D`. That helper sets read mode and submits the request through FECS I/O command port `0x1CA00`; the returned word is read from `0x1CB00`. FECS stores the low five GPC-count bits in DMEM `0x12F8`, bits 16-20 (`5` on this read) in `0x12FC`, and bits 24-28 (`10`) in `0x130C`. The latter fields feed separate setup structures; no second GPC loop bound is visible. The 2026-10-09 repeat read found raw fuse words `03:00.0=[01,02,00,00,3F,00]` and `04:00.0=[3F,01,01,00,00,00]`; logical GPC0–4 counts remained `5,5,6,6,6`, and GPC5 still returned `BADF2025`.

FECS routine `0x895` then loops to that DMEM GPC count, reads `0x502608 + 0x8000*gpc` through the same read helper, and stores each low-five TPC count for later context setup. It also reads the GPC-local `+0xC3C` and `+0xC30` PPC assignment data. The exact FECS code contains these count inputs as reads; no write to `0x409604` or `GPC+0x2608` appears in this path. Nouveau's `gf100_gr_oneinit()` uses the same `0x409604` and `GPC+0x2608` reads to build its GPC/TPC arrays ([Linux Nouveau source](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/nouveau/nvkm/engine/gr/gf100.c)).

This adds an early firmware consumer to the evidence: the five-GPC and per-GPC TPC counts are read before context state is built, then used as loop bounds and topology inputs. The empty fuse row is not among those five GPCs. Any 16-SM path must therefore either change topology before these reads or make the FECS/GPC setup discover a sixth GPC by another supported route. No such writer or remapping path has been found; no GPU write was attempted.

### Local CMP50HX VBIOS topology-init audit (offline, 2026-10-08)

The existing live ROM dump is `../CMP50HX.90.02.60.00.1A.live.rom` (1 MiB, SHA-256 `8a050986408828ec68c1b938e4bb95d2b901498915f5b2f4ea967a4986178780`). Its parsed comparison report, `../experiments/cmp50-vbios-comparison/runs/20260813T1207Z-live-prom/nvbios-comparison.txt`, uses PROM dumps with the same SHA and records 41 GR init lists and `GR_LISTS_IDENTICAL=yes` against the paired RTX 2080 Ti ROM; the reported GR difference is empty. Thus this VBIOS has no CMP-specific GR init list that sets a different GPC/TPC count.

An offline byte scan found no full dword literals for `0x409604`, `0x500A40`, `0x8200D8`, `0x820350`, `0x820A40`, `0x820C38`, `0x502608`, or `0x500C38` in the live ROM. The scan did find the known `0x409660` script references twice, which is a positive control for this encoding. This excludes those direct address literals from this ROM; it does not rule out an indirect encoding. Along with the parsed identical GR-list report, the VBIOS is not the missing topology override source found so far.

### FECS resource buffer reaches the context engine (local FUC trace, 2026-10-08)

Follow-up on the method `0x33`/`0x34` path at FECS IMEM `0x6436`: it loads the packed page-index/mode from `DMEM[0x1490]` and writes it to internal I/O `0x28300`, then writes `7` to `0x28400`. Helper `0x258B` takes the address from `DMEM[0x1494]` and writes it to context-engine I/O `0x28100` and `0x28E00`; the caller then drives command ports `0x1C000/0x1C100`. This confirms that method 49/50's slot-record address reaches the context engine.

The GPCCS command dispatcher does include opcode `0x21` (event 33 decimal) at IMEM `0x2CDD`, routing it to `0x2DAC`. This matches the GSP event byte, but the FECS/GPCCS pointer path has not been tied to the ResourceTree serialized buffer, and no walk of the GSP key/value layout is proven. GPCCS methods `0x33`/`0x34` submit their fixed DMEM register-list descriptors to the context engine, with the TPC portion bounded by `DMEM[0xAA8]`. The buffer pointer may still be context-engine input, but its contents have not been shown to encode a TPC-count or GPC-enable write.

### Requirement for a full +16-SM recovery (inference from live topology)
### Candidate GPCCS opcode-0x16 close-path field at GPC+0x938 (local audit, 2026-10-09)

GPCCS dispatch at `0x2DE0` routes opcode `0x16` to helper `0xAEE`. This matches GSP event 22 decimal, but the stream-to-dispatcher link is unproved. If this is that close record, the routine reads `GPC+0x938`, combines the result with saved DMEM state, and sends a computed value through I/O `0x20000`; exact port semantics remain unknown. A read-only host BAR0 snapshot returned `0x000281C0` for `0x500938 + 0x8000*gpc` on GPC0–4 of both cards and an absent-unit response on GPC5. The equal values do not resemble the per-GPC TPC counts.

Envytools names an offset-`0x938` register `STRAND_UNK38` and marks it 24-bit, but its XML places it in `gf100_gpc_ctxctl`, mapped at `GPC+0x2000`; that entry would be at `GPC+0x2938`, not the firmware's `GPC+0x938`. Read-only host BAR0 values at `0x502938 + 0x8000*gpc` were zero on GPC0–4, while `0x500938 + 0x8000*gpc` was `0x281C0`; these are distinct registers. The firmware accesses `GPC+0x938` from a GPCCS context/close path, but its field role is unknown; no TPC/SM enable role is established.

Both cards expose five GPCs and 28 active TPCs (`5+5+6+6+6`), while the full TU102 layout has six GPCs with six TPCs each. The raw fuse rows account for the eight missing TPCs: six in one all-disabled physical GPC row and one in each of two other rows. A mask change limited to the five GPCs visible to FECS could at most restore those two partial TPCs (+4 SM); reaching 72 SM also requires exposing the all-disabled GPC before or during FECS topology setup. The one-hot write to `0x409418` is an unresolved GPC registration/setup candidate, not evidence that a fuse-disabled GPC can be exposed. No Turing-specific TPC reconfiguration or count-override writer with a proven hardware effect has been found.

### Known resource-slot mapper excludes the captured event buffer (offline IDA, 2026-10-09)

The only direct caller found for `gpuResourceTreeSyncWriteBufferCache_inferred` is `kgraphicsRunPerGpcResourceInitHook_inferred`, which passes `entryIndex=0` and `cacheMode=1`; the cache record is therefore set 0 / slot 1. The only direct call to `kgraphicsPrepareResourceMemoryMapping_inferred` is through the wrapper now named `gpuResourceTreeEnsureResourceSlotMapped_inferred` at `0x565862C`. Its three call sites are all in `sub_525E628`, which requests resource sets 0, 2, and 20 at `resourceSlot = Graphics.instance + 2` (slots 2–9). The known mapper path does not consume set 0 / slot 1. Its later indirect callback through `Graphics+0xFB0` remains unresolved, and no other reader of the captured slot has been identified. This further weakens the proposed GSP event-to-GPCCS path; the matching event opcode is still only a candidate.

### Software GPC masks are metadata, not hardware controls (offline IDA, 2026-10-09)

`graphicsManagerGetGpcMask_TU102` forms its returned mask as `(1 << numGpcs) - 1` from valid cached topology data; the fallback path also turns a queried count into a contiguous software mask. `kgraphicsAddPhysicalGpcsToMask_TU102` only claims per-GPC engine slots and updates `gpcMaskByEngineSelector`; its only direct caller is `kgraphicsInitializeMemorySystemPerGpcResourceBitmap`, which builds software resource-index maps. `kgraphicsBuildPerGpcTopologyInfo_TU102` reads the per-GPC `0x2608` words and stores decoded counts in software topology records. No hardware count or mask write is shown in these paths. Changing these records could change driver reporting or resource placement, but does not show how to expose GPC5 or activate the eight fused-off TPCs.

### Host static-mask override probe does not reach hardware (local 610.43.03 source audit, 2026-10-09)

`kgraphicsLoadStaticInfo_KERNEL` gets floorsweeping masks with `NV2080_CTRL_CMD_INTERNAL_STATIC_KGR_GET_FLOORSWEEPING_MASKS` and copies the response into host `pPrivate->staticInfo`; `kgrmgrSetLegacyKgraphicsStaticInfo_IMPL` then copies it into a host cache. The source uses these cached masks in GPC/TPC query handlers, GPU information reporting, and a context-create check that only tests whether the GPC count is nonzero. For non-MIG GPU information, total TPC count comes from `NV2080_CTRL_GR_INFO_INDEX_SHADER_PIPE_SUB_COUNT`, not the per-GPC `tpcCount` array. No path sends a host-edited mask back to GSP or writes a GR topology register. The untracked `.analysis-tmp/19-host-static-mask-onebit.patch` changes only this host copy, so it is a report/cache probe rather than an SM activation path.

### TPC enumeration registry flags are not hardware writes (offline IDA, 2026-10-09)

`kgraphicsConstructEngine_IMPL` reads `RmVirtualTpcEnumerationType` and `RmForceBalancedSmTable` and stores them as `KernelGraphics+0x113C/+0x113D` software flags. The constructor branches only assign these fields; no MMIO write is in either registry path. These settings may affect later virtual-TPC enumeration or SM ordering, but their downstream readers have not been mapped, and no physical TPC-count change is established.

### SMC dynamic-TPC key is software partition state (offline IDA, 2026-10-09)

The string `RMDebugSMCDynamicTpcFs` is read only in `sub_53036B8`, within the SMC/vGPC skyline mapping path (`sub_5321528` → `sub_533A57C` → `sub_53036B8`). The DWORD is logged on a successful registry read; both success and failure then clear the same 16-byte block at state `+0x260`. The nearby code reads SMC mode, syspipe, hardware-GPC-order, and skyline settings and builds software GPC/TPC allocation maps. This path has no direct BAR0/MMIO write and does not use that DWORD to add TPC bits. The registry key name is not evidence of a physical TPC unlock control.

### GPCCS writes a six-bit value to GPC+0x1D20; role unknown (local FUC trace, 2026-10-09)

The exact TU102 GPCCS IMEM contains several write requests to `0x501D20 + 0x8000*gpc`, where `gpc` comes from DMEM `0xAA4`. Common init paths send value `0x3F`; another path sends `0x80000000`. Helper `0x337` selects write mode, and helper `0x2A1` submits the privileged request through I/O `0x1CA00` using an `IOWR` command. A subsequent path also sends `1 << DMEM[0xAA4]` to `0x409418`; host BAR0 readback was zero on both cards. The read-only 2026-10-09 snapshot returned `0x3F` for `GPC+0x1D20` on logical GPC slots 0–4 of both cards; slot 5 returned `0xBADF2025`. Yet slots 0–1 still report only five TPCs each at `GPC+0x2608` (`0x00040005`), while slots 2–4 report six (`0x00040006`). This shows `0x1D20=0x3F` is not sufficient to make all TPCs active. The local Envytools GPC XML does not name offset `0x1D20`; its role and any wider effect remain unknown.

### Physical fuse rows compact into five FECS GPC slots (mapping inference, read-only 2026-10-09)

The six raw OBJFUSE rows and five `GPC+0x2608` count slots are not index-aligned. BDF `03:00.0` has raw rows `[01,02,00,00,3F,00]`; BDF `04:00.0` has `[3F,01,01,00,00,00]`. Both expose five FECS slots with counts `[5,5,6,6,6]`, and slot 5 is absent-shaped. The active physical-row sets are therefore consistent with `[0,1,2,3,5]` and `[1,2,3,4,5]`; sorting those rows gives the same five-count sequence on both cards. IDA shows `kgraphicsResolvePhysicalGpcId_TU102` expanding a per-engine physical-GPC mask before mapping GPC IDs. This is a data-based mapping inference, not a direct read of the runtime map; do not treat logical BAR0 GPC slot numbers as OBJFUSE row indices.

### CTXCTL count registers and RED_SWITCH are separate controls (local Envytools plus FUC trace, 2026-10-09)

The local Envytools map places HUB CTXCTL at BAR0 `0x409000`: `0x409604` is `UNITS`, with `GPC_COUNT` in bits 0–4 and `ROP_COUNT` in bits 16–20; `0x409614` is `RED_SWITCH`. FECS writes `0x771` or `0x661` to `0x409614`; both values leave `POWER_GPC` (bit 5) and `ENABLE_GPC` (bit 9) set, so this write is not the GPC-count update. GPC CTXCTL is at `GPC+0x2000`; its `UNITS` register at `GPC+0x2608` has `TPC_COUNT` in bits 0–4. FECS reads `0x409604` at IMEM `0x70CA`, `0x70DD`, and `0x7147`, then saves fields to DMEM; its per-GPC loop reads `0x502608 + 0x8000*gpc`. These are direct reads in the exact 610.43.03 FUC image. No direct FUC write to either `UNITS` register has been found; the search for an alternate hardware count override remains open.

### Live RED_SWITCH state is enabled while unit counts stay limited (read-only, 2026-10-09)

On both cards, host BAR0 readback is `0x409614=0x770` and `GPC+0x2614=0xA20` for visible GPC slots 0–4; slot 5 is `0xBADF2025`. `0x770` has HUB `POWER_GPC`/`ENABLE_GPC` set, and `0xA20` has GPC `POWER_GPC`/`ENABLE_GPC` set plus unknown bit 11. At the same time, HUB `GPC_COUNT` is 5 and `UNITS.TPC_COUNT` is 5 on logical slots 0–1. The normal RED_SWITCH setup therefore does not supply the missing GPC or TPC counts. No write was made during this snapshot.

### FECS UNITS reads gate per-GPC initialization (local FUC trace, 2026-10-09)

FECS reads HUB `UNITS` at IMEM `0x70CA/0x70DD/0x7147`; the low five `GPC_COUNT` bits go to DMEM `0x12F8`. Its topology loop at IMEM `0x895` reads `GPC+0x2608` through IORD for each index below that bound and stores the low-five `TPC_COUNT` field. A later setup loop uses the same DMEM bound to write `0xA20` to each `GPC+0x2614` RED_SWITCH. Thus the active-unit counts are inputs to FECS setup, while RED_SWITCH is programmed after the count is read. The exact FECS image has no write to HUB or GPC `UNITS`; the remaining search is for a separate reset, fuse-override, or privileged writer that changes those inputs before FECS consumes them.

### CTXCTL UNITS write probe is plausible but unverified (local metadata audit)

The local Envytools RNNDB leaves access unspecified on both HUB `UNITS` (`0x409604`) and GPC `UNITS` (`GPC+0x2608`); its schema defaults such registers to `rw`. That is a register-database annotation, not proof that TU102 hardware accepts an override. The signed Booter path has a target-address write gadget, but its prior write to OBJFUSE RT bit `0x21168` read back zero. A later readback-only probe could test count writes such as `0x409604: 0x0A050005 -> 0x0A050006` and partial-GPC words `0x00040005 -> 0x00040006`, preserving other bits. The remote host is currently read-only, so this candidate was not written or tested. Even if accepted, reaching +16 SM also needs the fully fused-off physical GPC to become visible; changing count fields alone does not prove that.

### Turing A40 register comparison (read-only, 2026-10-09)

A two-card BAR0 snapshot read the GA100 candidate `0x820A40 + 4*gpc` as `0xBADF5040` for all six slots on TU102. In Turing GPC windows (`0x500000 + 0x8000*gpc`), `+0xA40` read zero on visible slots 0–4. `+0x2A40` returned the absent-unit-shaped value `0xBADF5040` on slots 0–4 and `0xBADF2025` on absent slot 5. A wider `+0xA00..+0xA7C` scan found the same repeated values in every visible GPC on both cards: `+0xA0C/+0xA2C/+0xA4C/+0xA6C = 0x00010000`, with `0xBADF5040` at alternating `+0xA1C/+0xA3C/+0xA5C/+0xA7C`. This pattern does not track the cards' different TPC fuse masks and does not identify a TPC reconfiguration mask. These reads used PCI `resource0` with `O_RDONLY` and `mmap.ACCESS_READ`; no writes were made. This scan did not find a Turing match for the GA100 table, but does not rule out an override elsewhere.

Address correction: the Envytools GPC CTXCTL block starts at `GPC+0x2000`. Its `MEM_BASE` at relative `0xA04` is BAR0 `GPC+0x2A04`; both cards returned `[0x42e03, 0x42e16, 0x42e29, 0x42e3c, 0x42e4f]` on logical GPC slots 0–4. `MEM_CHAN` at `GPC+0x2A0C` read zero. The repeated `0x00010000` words at `GPC+0xA0C` are outside CTXCTL and are not a TPC mask.

### TPC partition mode API is per TSG (local source review, 2026-10-09)

The 610.57.04 SDK defines `NV0080_CTRL_CMD_GR_SET_TPC_PARTITION_MODE` as setting the TPC partition mode of a TSG context. Its fields are `hChannelGroup`, mode (`NONE`, `STATIC`, or `DYNAMIC`), `bEnableAllTpcs`, and GR routing info. `KernelGraphicsContext` forwards the request as an internal RM control. The `bEnableAllTpcs` flag applies to context partitioning; it is not a per-GPC fuse-mask or physical-topology setter. The GSP `NV9067` partition-table path also stores a per-subcontext TPC assignment list and shows no global OBJFUSE or topology-mask write.

The `NV9067` SDK contract says `numUsedTpc` is the count used by one subcontext and each `tpcList` entry is a global logical index of an enabled TPC. The current read-only TPCONF map has global IDs `0..27`. This control assigns existing logical TPCs to a subcontext; it does not set the global GPC count or physical fuse mask.

### GPCCS PPC-to-TPC path queries current map (local FUC trace, 2026-10-09)

GPCCS IMEM `0xF66` loops over target offsets `0xC30`, `0xC34`, and `0xC38`. It calls helper `0x26A`, which calls `0x201`; that helper submits a request through command port `0x1CA00`, polls the command status, and reads response data through `0x1CB00`. The caller tests the returned word and builds a DMEM PPC count/mask. The FUC path has no direct IOWR to the target offsets. Its direct IOWR helper is used on separate GPCCS controls such as `0x501D20/0x501D9C/0x501D98`. This trace reads the current PPC-to-TPC map; it does not program it.

### GSP OBJFUSE descriptor setup (IDA audit, 2026-10-09)

The TU102 OBJFUSE HAL table installs `objfuseInitializeAccessSizeFlagsTable` at method `+0x270` and an aperture-range provider at `+0x278`; the provider returns BAR0 base `0x21000` and size `0x1000`. The table builder creates one `(accessSize=0, flags=0)` descriptor and a child ResourceTree view. Its identified wrapper, `objfuseInitializeFubAccessSizeFlags` at `0x518CE4C`, has no IDA code or data xrefs, so normal-boot creation of this view is unproved. `gpuWriteRegViaAperture` requires the view's descriptor base and key table plus an exact pair; missing state returns an error and can reach EBREAK. TPC offsets `0xC38..0xC4C` pass the separate OBJFUSE offset policy, but the register-access/JTAG gate, descriptor setup, and hardware acceptance remain separate conditions. This is a possible software write route, not a TPC-unlock result.

### Live TPCONF assignment maps (read-only, 2026-10-09)

Both cards reported GPC `UNITS.TPC_COUNT` values `[5,5,6,6,6]` on visible slots 0–4. `TPCONF.TPCID` values in the first 5 or 6 slots form the global ID set `0..27`; later slots are zero. The three PPC-to-TPC assignment words at `GPC+0xC30/+0xC34/+0xC38` are `[0x01,0x0A,0x14]` for slots 0–1 and `[0x09,0x12,0x24]` for slots 2–4; their popcounts sum to the matching 5 or 6 TPCs. These maps were identical on both cards despite different raw fuse rows. Envytools marks `TPCID` and `TPCCNT` as context-switched; live `TPCCNT` readback was zero. This records the current 28-TPC logical map, not a control that changes physical fuse availability. The snapshot used `resource0` with `O_RDONLY` and `mmap.ACCESS_READ`.

### GPCCS `0x1D9C` one-bit signed-Booter experiment (2026-10-09)

A guarded 610.43.03 candidate targeted only BDF `0000:03:00.0`: when BAR0 `0x501D9C` read `0x000F0000`, the existing signed Booter writer was repurposed to write `1` there. On candidate boot `28aecf22-aee6-4abc-9592-046e332c058b`, the before marker showed `0x000F0000`, the Booter-write marker appeared, and the immediate readback still showed `0x000F0000`. An earlier single-pass host BAR0 capture during that candidate boot read zero from GPC0–GPC4 and `0xBADF2025` from absent GPC5. This differs from the repeated restored-stock capture below, so a BAR0 read cannot be assumed to show the GPCCS I/O value without proving the mapping and timing.

CUDA Driver API `CU_DEVICE_ATTRIBUTE_MULTIPROCESSOR_COUNT` reported 56 on each card with the candidate loaded. The stock modules were restored from the saved copies, their hashes were verified, and the host was rebooted to boot ID `fbe65163-a9b3-4181-aaa5-4b9790e6712f`. With stock 610.43.03 loaded, both cards still reported 56 SM, 0% use, and 0 MiB allocated; no candidate markers or GSP/Xid fault lines appeared. Stock module SHA-256 values: `nvidia.ko` `4ab5759bc3c314b92ab39267f77e837a6af81cd2fc3e3ea9ce73f7b98ad0d937`; `nvidia-uvm.ko` `0c23d098ff50e737b9d10e5a7af30a9cefc7d505c1fd41c08909ded8cf2924e9`.

### Restored-stock GPCCS-window snapshot (read-only, 2026-10-09)

On stock boot `fbe65163-a9b3-4181-aaa5-4b9790e6712f`, three `O_RDONLY` BAR0 samples 200 ms apart returned the same values for GPC0–GPC4 on both cards: `0x501D20=0x3F`, `0x501D78=0`, `0x501D98=0`, and `0x501D9C=0x000F0000`; GPC5 returned `0xBADF2025`. The first single-pass capture on this boot had reported zeros at `0x501D9C` on BDF `0000:04:00.0`, but the following three samples showed `0x000F0000` there too. OBJFUSE fuse rows remained BDF 03 `[1,2,0,0,0x3F,0]` and BDF 04 `[0x3F,1,1,0,0,0]`. A direct BAR0 read of `0x20500` was zero on both cards; the speculative `0x520500 + (gpc << 15)` reads were `[0x4044,0xBADF2025,0xBADF1100,0xBADF1100,0xBADF1100]` on each. These host BAR0 values vary by capture/context and do not reproduce the GPCCS I/O read path or track the active fuse masks; they do not identify a GPCCS-side reader.

This signed-Booter write path did not change its immediate readback or expose an SM. It does not prove `0x501D9C` is read-only: a separate direct BAR0 one-bit poke changed its immediate readback transiently, but also left the SM count at 56. The GPCCS I/O view, register meaning, and activation timing remain unknown. The exact-image scan below found no direct literal reads of `0x501D9C` or `0x501D78`; next work must test for computed I/O addresses or a hardware consumer before another write.

### Exact Falcon re-decode of GPCCS candidate accesses (2026-10-09)

I rebuilt upstream Envytools `envydis` at commit `f102b82` in the local analysis container and decoded the exact 610.43.03 FECS and GPCCS IMEM images with `-m falcon -V fuc6 -n -i`. Their SHA-256 hashes match the saved inputs: FECS `1be861e5ce2eb6349d5a24d91b4280735c09a217941485e9eace9d3e80572cea`; GPCCS `f8a57f19da68a98131dcb736d66ceae7cd145e1de214427866b8036a7b713c4b`. The fresh output has 9,623 FECS and 4,159 GPCCS lines and matches each saved disassembly exactly.

In the exact GPCCS image, the direct literal `0x501D9C` occurs once, at IMEM `0x1A2D` inside routine `0x1A04`. The path loads its input, places it in the write value, then calls `0x337`; `0x337` reaches the generic IOWR helper. Both stock callers pass zero. The direct literal `0x501D78` occurs once at `0xE1A` in the `0xDF4` path, which also calls `0x337`. No direct IORD of either literal appears in GPCCS. The exact FECS image has no direct literals for `0x501D9C`, `0x501D78`, or `0x20500`.

The literal `0x20500` occurs three times in GPCCS at IMEM `0x5E8`, `0x616`, and `0x644`; each routine immediately uses IORD with index zero and stores the returned word in `DMEM[0xA68]`. The selector `0x1E` path later combines the low six bits of that saved word with its payload before writing `0x501D78`. This is a real firmware read path for `0x20500`, but does not prove that the Falcon I/O address aliases the same-numbered host BAR0 address. The direct-literal audit finds no firmware read of `0x501D9C` or `0x501D78`; a computed address or a non-FECS/GPCCS consumer remains possible. A scoped source scan of the open GPU kernel modules and published Turing headers also found no literal references to these three offsets.

### GPCCS `0x1D9C` write completion path (exact FUC6, 2026-10-09)

Routine `0x1A04` writes its saved input to `0x501D9C + (gpc << 15)` through `0x337`, then calls `0x1999` with value `1` and calls `0x1972`. `0x1999` first calls `0x1972`, writes `-1` to Falcon I/O `0x33F00`, and sends its input to `0x501DA8 + (gpc << 15)` through helper `0x32F`. `0x1972` writes `2` to I/O `0x23800`, polls I/O `0x33F00` until zero, and writes `2` to I/O `0x21800`. After that wait, `0x1A04` writes `0xFFFFFFFF` to `0x501D98`, calls `0x1999` with value `2`, then writes `1` to I/O `0x21800`.

The completion path polls the Falcon command port `0x33F00`; it never reads back `0x501D9C`. This is an asynchronous GPCCS I/O write followed by a separate command handshake, not a confirmed read-modify-write of a TPC mask. The meanings of `0x501DA8`, `0x23800`, and `0x21800` remain unknown. A host BAR0 write to the same numeric address does not reproduce this transaction.

### Normal CUDA context exercises the GPCCS setup path (live, 2026-10-09)

On stock boot `fbe65163-a9b3-4181-aaa5-4b9790e6712f`, I captured `resource0` through `O_RDONLY` mappings, created one CUDA context per card, loaded a one-thread PTX kernel containing only `ret`, launched it once, then destroyed the context. Before each card's context, `0x501D78 + (gpc << 15)` was zero on GPC0–GPC4. After the kernel, it was `0x003F0000` on all five visible GPCs of both cards, and it stayed at that value after context destruction and a two-second idle wait. `0x501D20` stayed `0x3F`; `0x501D98` stayed zero; `0x501D9C` stayed `0x000F0000`.

The CUDA Driver API reported 56 SM on each card. After the probe both cards returned to 0% utilization and 0 MiB use; the boot ID was unchanged and no Xid or GSP fault appeared. The OBJFUSE rows remained different: BDF 03 `[1,2,0,0,0x3F,0]`, BDF 04 `[0x3F,1,1,0,0,0]`.

This live transition confirms that normal GPCCS setup writes the `0x501D78` record. Its high six bits become `0x3F` on every visible GPC, including GPCs whose fuse-derived active masks are zero or partial. In the exact FUC, that field is `(DMEM[0xA68] & 0x3F) << 16`; the only static writes to `DMEM[0xA68]` are results from GPCCS IORD at Falcon I/O `0x20500`. Thus the setup read supplies `0x3F` in these runs, while the same-numbered direct host BAR0 read of `0x20500` remains zero. This proves the host BAR0 read is not a usable alias for the Falcon I/O read. `0x501D78` carries a full six-lane setup value, not the per-GPC fuse-derived active-TPC mask, and this normal context did not expose any SM.

### HUB `UNITS.GPC_COUNT` signed-Booter probe (live, 2026-10-09)

The exact 610.43.03 FUC reads HUB `UNITS` at BAR0 `0x409604`; the Envytools map identifies bits 0–4 as `GPC_COUNT`. A read-only snapshot on both cards returned `0x0A050005` (count 5), while `GPC+0x2608` on slot 5 returned absent-unit value `0xBADF2025`.

A guarded candidate was built for `7.2.9-cmp50hx` and installed only on disk. On BDF `0000:03:00.0`, it used the signed Booter writer to try `0x0A050006` at `0x409604` only after the raw pre-read matched `0x0A050005`. Candidate boot `f534a4cb-725d-430a-9859-f58aa174622c` logged the write marker, but the immediate post-Booter readback remained `0x0A050005`. After boot both cards still read count 5, GPC5 remained absent, and CUDA Driver API reported 56 SM per card. No Xid/GSP fault appeared; both cards returned to 0% use and 0 MiB.

The candidate source also retained an earlier test-only host static-mask override: on BDF 03 it reported GPC0 as `mask=0x3F,count=6` instead of `0x3E,5`. That software-only edit is separate from the HUB write and has previously left the hardware count at 56. Thus the direct `0x409604` write was not accepted through this Booter path; the full-boot SM result had the extra host-reported mask change.

I restored stock `nvidia.ko` and `nvidia-uvm.ko`, rebooted to `d1aa72fd-dfe0-4743-b19a-9c3f7ba0da0e`, and verified their saved SHA-256 values. Stock again reports 56 SM on both cards and `0x409604=0x0A050005`. This does not prove the register is read-only; it rejects this writer path and value as an unlock.

### GPC0 `TPC_COUNT` +1 signed-Booter probe (live, 2026-10-09)

To test the per-GPC count separately, I removed the earlier host-only mask override from the build tree and built a guarded candidate for BDF `0000:03:00.0`. It attempted `0x00040006` at GPC0 `UNITS` BAR0 `0x502608` only when the pre-read was `0x00040005`. On candidate boot `1d54f247-bbb5-43da-9ca9-6cc69b96013c`, an early read returned `0xBADF1200` and skipped the write. Later, when it read `0x00040005`, the Booter-write marker appeared, but the immediate post-Booter readback remained `0x00040005`.

After driver init, both cards still had HUB `GPC_COUNT=5`, GPC0 `TPC_COUNT=5`, and absent GPC5 (`0xBADF2025`). CUDA Driver API remained 56 SM each; both cards were idle and no Xid/GSP fault appeared. I restored stock modules and rebooted to `93d08403-c5be-419f-8eff-83c1d4b26d8d`; saved stock hashes, 56 SM per card, HUB count 5, and GPC0 count 5 were verified.

The signed-Booter path did not change either tested count field: HUB `0x409604` and per-GPC `0x502608`. The available setup already reports five GPCs and per-GPC counts `[5,5,6,6,6]`; directly increasing GPC0's count was not accepted. This still does not rule out another hardware write path or another topology control.

### Direct BAR0 count-write pulse (live, read/write/restore, 2026-10-09)

On restored-stock BDF `0000:03:00.0`, I used `resource0` with `O_RDWR|O_SYNC` to pulse `0x409604` from `0x0A050005` to `0x0A050006`, then restored the original word immediately. The probe readback stayed `0x0A050005`; the immediate restore and a later `O_RDONLY` read also returned `0x0A050005`. Both cards remained at 56 SM, 0% use, and 0 MiB; no Xid/GSP fault appeared. Together with the signed-Booter attempts, this rejects two direct write routes to the HUB/per-GPC count fields. A successful unlock may need the full GR block setup and a different topology control; GPC5 still reads absent before such setup.

### FECS GPC loop requires each block to answer (exact FUC6, 2026-10-09)

The FECS image reads HUB `UNITS.GPC_COUNT` at IMEM `0x70CA`, masks it to five bits, and stores it in `DMEM[0x12F8]`. At `0x4269`, a loop bounded by that count reads `0x502800 + (gpc << 15)` for every GPC and saves each result. A second loop at `0x42B4` writes per-GPC setup data to `0x502500 + (gpc << 15)` and selector `0x1D` to `0x502504 + (gpc << 15)`. Later, the readiness loop at `0x719A` reads the same `0x502800` word for each GPC and waits until it equals `0x87654321` before advancing to the next GPC.

On both CMP50HX cards, direct host BAR0 reads at logical GPC window 5 return `0xBADF2025`, while HUB `GPC_COUNT` is 5. **Inference:** changing only the count to 6 would make FECS run its sixth logical-window setup and readiness check against a currently absent/unresponsive window. A viable +16-SM path likely needs to add the fully fused physical GPC to the engine map, then initialize its per-GPC state before that loop can complete. The exact block-enable control is still unknown.

### Physical GPC mask and compact logical windows (topology correction, 2026-10-09)

The prior `CMP50_HOST_STATIC_MASK_META_V1` read-only snapshots reported five-set-bit physical GPC masks: BDF 03 `0x2F` (physical IDs 0,1,2,3,5) and BDF 04 `0x3E` (IDs 1,2,3,4,5), each with `gfxTpc=28`. The mask probe's separate host override changed only BDF 03's GPC0 TPC mask/count; it did not change these GPC masks. OBJFUSE rows give active TPC counts per physical ID 0–5 of BDF 03 `[5,5,6,6,0,6]` and BDF 04 `[0,5,5,6,6,6]`. Direct BAR0 logical GPC windows 0–4 report `[5,5,6,6,6]` on both cards, and logical window 5 returns `0xBADF2025`.

The GSP contains a compaction path: `kgraphicsExpandGpcMaskToIndexList_TU102` expands a physical GPC mask to IDs, `kgraphicsResolvePhysicalGpcId_TU102` maps a logical GPC ordinal to its physical ID, and `kgraphicsBuildPerGpcTopologyInfo_TU102` walks logical slots while resolving physical IDs. **Inference:** logical BAR0 window 4 maps to physical GPC 5 on both cards; the `BADF` at logical window 5 does not mean physical GPC ID 5 is absent. In prior notes, references to “GPC5” returning `BADF` mean logical BAR0 window 5. The excluded fully fused block is physical GPC 4 on BDF 03 and physical GPC 0 on BDF 04. Thus FECS/GPCCS already initialize the five active physical GPCs; reaching +16 SM requires a way to include the fully fused GPC and restore one partial TPC in each of two other GPCs. Increasing the count alone does not change the physical mask, and both tested count-write routes left the count at 5.

### Booter probe timing audit (2026-10-09)

The earlier `*_AFTER_V1` probes were placed after `s_cmp50ApplyGen2Policy(pGpu, "post-booter")`, following the **stock Booter** execution at `cmp50_v525_stock_booter`. The exploit call returns earlier, at `kgspCmp50SetExploitMode(NV_TRUE)` / `_kgspCmp50ExecuteBooterFreshMeta` / `kgspCmp50SetExploitMode(NV_FALSE)`, before signature rebuilding, SEC2 sanitization, and the stock continuation. Thus these samples prove that no change survived the full boot flow; they do not prove that the target never changed immediately after the exploit.

The probe also reused signature slots `0xBCCC` and `0xBCE8`, whose baseline roles are the value and target of the final SEC2 `RESET_PLM` write (`0xFF` to `0x8403C4`). A `BOOTER_WRITE` log marks payload preparation, not hardware execution or acknowledgment. Earlier conclusions calling these unchanged late readbacks rejected writes were too strong. The direct runtime BAR0 count pulse remains an immediate read/write/restore observation. Before another firmware write experiment, preserve the baseline reset sequence and obtain the earliest post-exploit readback with the known FECS/SEC2 writes as controls.

### Signed-Booter payload extent and extension constraint (2026-10-09)

The stockflow patch allocates a `0xFA00`-byte signature buffer. Its current active ROP tail includes the WPR2 and SEC2 `RESET_PLM` writers, then the ACR mutex/token release at `0xBD08..0xBD4C`, startup-sentinel clear, and NVIDIA native cleanup/halt at `0xBD50..0xBD6C`. The previous count probe changed `0xBCCC` and `0xBCE8` inside this live sequence; it did not add an independent writer. Although the allocation extends beyond `0xBD6C`, no current chain path to the later bytes has been established. Treating those bytes as an executable extension would be an assumption. A valid next probe must preserve WPR2 and `RESET_PLM`, explicitly chain a target write before the existing release/cleanup tail, and capture an execution/readback signal from that same exploit pass.

### BooterLoad image and SEC2 IMEM read barrier (2026-10-09)

The TU102 BooterLoad archive in the matching open-driver tree contains a 59,136-byte image. Its header gives OS code `(offset=0,size=0x100)`, secure app code `(offset=0x100,size=0x8400)`, and OS data `(offset=0x8500,size=0x6200)`. **Inference:** the app-code bytes are protected/encrypted at rest: both production and debug app-code ranges have about 7.99 bits/byte of entropy, and FUC5/FUC6 decoding of the raw image does not recover the payload's asserted gadget behavior. The load path marks the app code secure.

On the remote BDF 03 card, the SEC2 Falcon BAR0 base is `0x840000`; its IMEM port 0 is at `0x840180/0x840184`, and port 1 at `0x840190/0x840194`. Read-only BAR snapshots showed `IMEMC0=0`, `IMEMD0=0xBADF5408`, `IMEMC1=0`, and `IMEMD1=0`. I changed only the IMEMC address selector on each port, sampled IMEMD at the Booter PCs, then restored both original control values (`0`). Port 0 still returned `0xBADF5408`, and port 1 returned zero. The image bytes needed to validate PCs `0x0CBD`, `0x1F89`, `0x10AA`, and `0x7C43` are therefore not available through this host BAR path. No SEC2 PLM/reset or firmware-content write was performed.

Afterward the host remained on stock boot `a70952db-5691-4f84-a9b2-1c9fc03680ba`; both installed module hashes matched the saved stock values, both GPUs stayed at 56 SM / 0% / 0 MiB, and the filtered kernel log contained no NVIDIA Xid or GSP error. The previous `0x10AA` writer description remains a source/payload annotation, not a fresh disassembly result. Any new writer probe still needs to preserve the established WPR2/`RESET_PLM` path and produce same-pass evidence.

### Unconditional GPC0 count probe using the final writer slot (2026-10-09)

The new candidate removed the host-side `TPC_COUNT==5` guard, because both first-pass reads return `0xBADF1200` before GSP setup. It set `pSignatureVa[0xBCCC]=0x00040006` and `[0xBCE8]=0x00502608` on both cards, reusing the final `RESET_PLM` writer slot; the earlier WPR2 and reset-window setup stayed unchanged. The setup markers confirm both payloads were prepared, but do not prove either protected write executed.

The candidate was built from the saved 610.43.03 source tree with only `nvidia` and `nvidia-uvm` modules selected. Candidate hashes: `nvidia.ko` `88bc3ef040e1e646e05c6e97014a4446cab6bed010a38ec36bd61452add55e1a`; `nvidia-uvm.ko` `1e4cc4686bb8662bc0098c0ced25eebae9033c151c81c7787e7ecc8517bb962b`. The stock backup and restore script are under `/home/xrip/tmp/cmp50-gpc0-count6-unconditional-20261009/deploy` on the remote host.

On candidate boot `09f70468-458c-4534-bf71-91e2968f6ff8`, each card's SEC2 Booter returned mailbox error `0x15` at trace PC `0x1D06`. The stockflow gate logged `SIGNED_EXACT_STATE_MISMATCH`; GSP-RM exhausted 4/4 boot attempts and `RmInitAdapter` failed for both devices. GPC0 remained unreadable (`0xBADF1200`) during failure, so there is no TPC-count readback and no SM-unlock result. The earlier `0x21C38` probe reused the same final writer slot and booted cleanly, so this failure cannot be attributed to slot reuse alone. **Inference:** the GPC0 target may be invalid before block setup; the exact cause of mailbox `0x15` remains unknown.

The restore script put the stock modules back and rebooted to `600a5742-6bc6-4e4f-9970-27619658a2fc`. Stock hashes matched, both cards returned at 56 SM, 0% use, and 0 MiB. The next protected write experiment must add a separate chained writer while retaining the final `RESET_PLM` and cleanup path.

On that restored-stock boot, GPC0 `UNITS` at BAR0 `0x502608` was readable as `0x00040005`. I pulsed it to `0x00040006` through `resource0` with `O_RDWR|O_SYNC`; immediate readback remained `0x00040005`, and the restore/readback also remained `0x00040005`. Both cards stayed at 56 SM, idle, with the original stock module hashes. This is a direct rejection of the host BAR write route after GSP initialization, separate from the earlier pre-init `BADF` observation.

### Read-only lifecycle and old-probe execution audit (2026-10-09)

A baseline-payload driver with read-only logs booted as `157ee0de-2916-4a73-b772-5bbd97b0db69`. On both cards, GPC0 `0x502608` stayed `0xBADF1200` and `0x501D9C` stayed `0xBADF1201` before the exploit, immediately after it, after SEC2 sanitization, and after the first stock Booter. The known SM-speed control changed from zero to `0x88888888` immediately after the exploit, validating the original writer flow. At GSP-ready, GPC0 became `0x00040005`, `0x501D9C` became zero, and RESET_PLM became `0xEF`. Later stock retries showed `0x501D9C=0xF0000` before GSP-ready cleared it again. HUB count and fuse0 remained stable throughout.

The saved journal for the earlier GPC0 count candidate (`1d54f247-bbb5-43da-9ca9-6cc69b96013c`) proves the guard skipped its first exploit because the target read `BADF`. Its later payload-preparation markers were followed by `PERSISTENT_READY_STOCK_SIGNATURE_PASS` and `RETRY_REJOIN_STOCK_BOOTER`, with no new exploit commit. Therefore that candidate did not verify an executed protected write to GPC0 UNITS. These files are retained at `.analysis-tmp/34-topology-lifecycle.log` and `.analysis-tmp/35-old-gpc0-probe-order.log`. Stock was restored and verified at boot `a70952db-5691-4f84-a9b2-1c9fc03680ba`, 56 SM per card, idle.

### RM reconfiguration-mask query (read-only, 2026-10-09)

The existing `verify/rm_issue_rate.c` helper was built and run on both stock devices. Its ordinary GPU/GR queries succeeded, confirming the RM ioctl client and subdevice setup. `NV2080_CTRL_CMD_GR_GET_TPC_RECONFIG_MASK` (`0x2080123B`) and its GPU alias (`0x208001E7`) returned RM status `0x56` (`NV_ERR_NOT_SUPPORTED`) for logical GPCs 0–5 on both cards. The internal floorsweeping query (`0x20800A26`) also returned `0x56` through this user RM path; zeroed output on an error is not evidence that the masks are empty. The host wrapper is DEBUG/DEVELOP-only. The GSP IDB contains a function currently labeled `nv2080CtrlGrGetTpcReconfigMask_handler` at `0x52DE954`, but `xrefs_to` finds no references to it, so its association with command `0x2080123B` is unverified. Its decompilation reads a request-count/key-value list from `pKgrStaticQueryCache+0x2990` and copies cached values to the caller; it does not show a GPU register access. Do not treat that unreferenced body as a TPC reconfiguration-mask handler. The stock user RM path provides no usable reconfiguration-mask read or write.

The only public TPC `SET` control found is `NV2080_CTRL_CMD_GR_SET_TPC_PARTITION_MODE` (`0x2080122C`). Its parameters name a TSG channel group and select `NONE`, `STATIC`, or `DYNAMIC` partitioning with `bEnableAllTpcs`; the kernel forwards it to a per-context internal control. It changes TPC assignment for a TSG, not the device's physical GPC/TPC floorsweeping mask, so it is not a global SM-unlock route.

### GSP per-GPC topology build path (2026-10-09)

IDA shows `kgraphicsBuildPerGpcTopologyInfo_TU102_inferred` (`0x5263A24`) iterating logical GPCs. For each slot it reads the per-GPC topology word from `0x502608 + 0x8000*gpc`, stores its low five bits, reads the cached per-GPC count, resolves the logical slot to a physical GPC ID, then calls a Graphics callback to decode the packed count into `activeTpcCountForGpc`. It accumulates the resulting per-GPC totals in a private topology record. `kgraphicsBuildGpcTpcPeTopology_inferred` (`0x524D7B0`) then builds the per-GPC TPC/PE resource topology. This path constructs software topology from the physical mask, fuse-derived cache, and count word; it does not write either the physical GPC mask or the TPC fuse mask.

Together with the FECS loop above, this confirms that changing a count alone is insufficient: the physical mask and active-TPC data feed the topology builder before the per-GPC hardware setup loop. A +16 path would need a supported way to add the fully fused physical GPC and restore the partial TPCs, then let GSP/FECS/GPCCS run their normal initialization for those blocks. No such writer has been found.

### Physical GPC map construction input (2026-10-09)

Correction from assembly and repaired call types: `graphicsManagerGetGpcMask_TU102_inferred` (`0x52F47B4`) returns the complement of the physical GPC disable fuse mask, clipped to the GPC capacity (see audit below). The initial count-only interpretation was wrong. `kgraphicsAddPhysicalGpcsToMask_TU102_inferred` (`0x52FA294`) inserts IDs from a supplied physical-GPC list into software selector/reverse-map arrays at engine-state offsets `+0x3D0/+0x3F0`. Its caller, `kgraphicsInitializeMemorySystemPerGpcResourceBitmap_inferred` (`0x5326958`), consumes `pGpcTopologyRows` to build per-GPC resource bitmaps. No register write occurs in this path.

### SMC caller context and actual GraphicsManager mapping callback (2026-10-09)

The caller trace now reaches `0x5311B2C`, which uses control `0xC6370105`. Local SDK `ctrlc637.h:317` identifies it as `NVC637_CTRL_CMD_EXEC_PARTITIONS_EXPORT`: export SMC execution-partition resource and placement information. This wrapper calls `0x53284F4`, which in turn calls the software resource initializer `0x5326958`. The wrapper and the selector-mask expansion branch in `0x5237FE0` share gates at GPU byte `+1689` and GPU pointer `+7928`, then state `+28672/+1568/+1576`. The exact flag names and TU102 command dispatch remain unverified. This is evidence of partition allocation, not a proven normal TU102 hardware-enable route. IDA names the wrapper `smcExecPartitionReconfigureWithExport_inferred` and the layout function `smcApplyPartitionGpcResourceLayout_inferred`.

Replaying the **GraphicsManager** binder `0x5B8F8A8..0x5B911D8` for TU102 HalVarIdx 37 selects `+0x1F0 = 0x52F4620` at store `0x5B90ADC`; the subsequent feature initializer leaves it unchanged. RISC-V instructions show a four-argument ABI with an output pointer in `a3`. The method calls manager `+0x120` to get a mask, finds its Nth set bit, and stores that bit index to the output (`0x52F4680..0x52F46B8`). It writes no GPU register. HexRays loses the indirect call's output/local and hides the successful loop, so the assembly is the evidence. IDA now names it `graphicsManagerLogicalToPhysicalGpcFromMask_inferred` and records the ABI and decompiler limit.

The same replay selects `+0x120 = 0x52F47B4`. The next assembly audit below corrects its initially misleading count-only decompilation. The selector-mask branch belongs to partition context; the normal branch instead maps through the physical fuse mask. An initial replay of the **Graphics** binder selected `0x5253060` at the same offset; that was the wrong owner class and was corrected in IDA. The missing-GPC startup route and a working TPC enable method remain unresolved.

### Physical GPC fuse source recovered and checked read-only (2026-10-09)

The GPC mask getter's assembly passes `(pGpu, pFuse, 0xFF00002D, &rawGpcDisableMask)` to OBJFUSE slot `+0x118` at `0x52F4820`. It complements the output at `0x52F482C..0x52F4834` and ANDs it with the capacity mask at `0x52F48D0`. The fallback also keeps this AND. **Earlier count-only/contiguous logical mask claims in these research notes and IDA comments are superseded.** The `+0x10` topology field is a physical GPC-ID capacity bound here, not the active GPC count; its current `numGpcs` name needs care.

TU102 OBJFUSE binder replay selects `+0x118 = 0x5175010` at store `0x5B9A4E0`. Its `0xFF00002D` case reads relative `0xC1C`, shift 0, mask `0xFFFFFFFF`, through the existing `+0x100` reader. With the TU102 aperture base `0x21000`, this is BAR0 `0x21C1C`. The routine is now named `objfuseQueryField_TU10x_inferred`. Reproduction: `.analysis-tmp/39-trace-topology-mask-callbacks.py`.

A remote `O_RDONLY`/`mmap.ACCESS_READ` capture on stock boot `600a5742-6bc6-4e4f-9970-27619658a2fc` returned raw GPC disable masks `0x10` on `03:00.0` and `0x01` on `04:00.0`. Clipping their complements to six bits gives `0x2F` and `0x3E`. The TPC rows were unchanged: `[01,02,00,00,3F,00]` and `[3F,01,01,00,00,00]`. The normal `0x52F4620` Nth-set-bit mapper therefore produces physical lists `[0,1,2,3,5]` and `[1,2,3,4,5]`, agreeing with the compact live slot counts. No register write, module change, workload, or reboot occurred.

Forced indirect-call operand types with `ida_nalt.set_op_tinfo` at `0x52F4820` and `0x52F467C` restored both the fuse-mask dataflow and the successful mapping loop in HexRays. Names, locals, and correction comments were saved to the IDB. `apply_callee_tinfo` alone did not repair these calls. IDA immediate searches returned no matches even for these assembly-confirmed split constants, so negative immediate-search results cannot exclude their use.

This establishes the normal physical topology read path. It still does not establish that changing GSP's reported mask enables hardware: the missing GPC's register window is absent, and changing topology data alone could make initialization address an unavailable block. A usable unlock requires hardware access to those blocks as well as consistent GSP/FECS/GPCCS initialization.

### Physical GPC-disable host pulse (hardware, 2026-10-09)

After the user requested hardware work, both GPUs were confirmed idle at 0% / 0 MiB and 56 SM on stock boot `600a5742-6bc6-4e4f-9970-27619658a2fc`. Wake-on-LAN on `enp6s0` was `g`. A single-card guarded probe (`.analysis-tmp/40-gpc-mask-host-pulse.py`) opened BDF `03:00.0` BAR0 with `O_RDWR|O_SYNC`, required raw GPC disable mask `0x10`, attempted `0` at `0x21C1C`, read it immediately, then restored the original word in `finally` and checked readback.

Result: `before=0x10`, `attempted=0`, `immediate=0x10`, `restored=0x10`. This direct host BAR0 store did not change the physical GPC-disable word. The result adds GPC-disable evidence to the earlier ignored host TPC-mask and count writes; it does not establish the response to a signed-Booter or other internal privileged write, nor identify an override register.

Post-probe CUDA driver queries still returned 56 SM on both cards, at 0% / 0 MiB. The boot ID and both installed module hashes matched stock (`nvidia.ko` SHA-256 `4ab5759bc3c314b92ab39267f77e837a6af81cd2fc3e3ea9ce73f7b98ad0d937`; `nvidia-uvm.ko` `0c23d098ff50e737b9d10e5a7af30a9cefc7d505c1fd41c08909ded8cf2924e9`). A filtered kernel journal for the preceding five minutes had no NVRM/Xid/GSP/RmInitAdapter messages. No workload, driver deployment, module reload, or reboot occurred. IDA comments at the mask getter and OBJFUSE query now include this result.

### Fuse-relative reconfiguration candidates and PLM recovery (2026-10-09)

The published GA100 and TU102 `dev_fuse.h` files use the same relative offsets for NVDEC-disable (`+0x378`) and secure-GSP-debug-disable (`+0x74C`), with fuse bases `0x820000` and `0x21000`. Thus GA100's reconfiguration candidates belong to the **fuse aperture**, not the earlier PGRAPH-base guesses. TU102 candidates are `0x210D8` (PLM), `0x21350` (OPT_GPC_DISABLE), and `0x21A40+4*gpc` (override). Their exact TU102 semantics remain inferred, but they are all readable: both cards returned `0xFFFFFF8F` at `0x210D8`, zero for all six override words, and `0x10` / `0x01` at `0x21350`, matching `0x21C1C`. Capture tool: `.analysis-tmp/41-read-fuse-reconfig-candidates.py`.

A BDF03-only host pulse at `0x210D8` attempted `0xFFFFFFFF`, preserving the upper bits of `0xFFFFFF8F`. Immediate readback was `0xFFFFFE8E`; writing the original word back also returned `0xFFFFFE8E`. It did not open the candidate permissions, and direct restoration failed. This is a changed/sticky state, not an ignored write. Both GPUs remained idle at 56 SM with no new filtered NVIDIA errors. The user approved recovery reboot and then authorized all needed remote operations for this research. Stock reboot `e6f977d1-46de-40d1-8ad9-cc4bf1026d70` restored `0xFFFFFF8F` on both cards; masks and override words were unchanged, both GPUs were healthy, and NIC WoL was `g`. **Do not repeat the host PLM pulse**; its access/lock behavior remains unknown. Tool `.analysis-tmp/42-fuse-reconfig-plm-host-pulse.py` is an experiment record, not a safe general-purpose restore operation.

### Independent signed-Booter PLM-only candidate (2026-10-09)

The new candidate adds a writer for `0x210D8=0xFF` on BDF03 only, gated on the observed original PLM `0xFFFFFF8F`. It preserves the existing WPR2 and both RESET_PLM writers, copies the entire 26-dword cleanup tail from `0xBD08..0xBD6C` to `0xBD38..0xBD9C`, sets prior pop-r0 at `0xBCFC` to the next value `0xFF`, and inserts a complete writer record at `0xBD08..0xBD34`. This explicitly chains the new record before the unchanged release/sentinel/native cleanup words. The payload layout follows the working writer records; raw encrypted Booter bytes still do not independently prove gadget behavior. No override or raw fuse-mask write is added.

Five existing lifecycle points now read the candidate PLM, OPT/status GPC-disable masks, GPC0 override, and TPC0 status. These same-pass reads distinguish payload preparation from executed writes. Candidate `nvidia.ko` SHA-256 is `9b967ebbb589ac32d95f32e61dad603906752d4d8a62c72ccc4be94788902900`; UVM `1e4cc4686bb8662bc0098c0ced25eebae9033c151c81c7787e7ecc8517bb962b`. The selected two-module build succeeded for `7.2.9-cmp50hx`. Source backups, patch, build log, artifacts, and stock module backups are under `/home/xrip/tmp/cmp50-fuse-reconfig-plm-20261009`. Both build-source files were restored byte-for-byte before deployment. Local tools are `43-prepare-fuse-reconfig-plm-probe.py`, `44-stage-fuse-reconfig-plm.sh`, `45-restore-fuse-reconfig-plm-stock.sh`, and `46-save-plm-probe-and-restore-source.py` in `.analysis-tmp`.

The guarded staging check first refused an inherited old payload-marker expectation before mutation; that check was corrected to require the new payload and readback markers. Staging then succeeded with both exact candidate hashes, stock backups, idle GPU guards, ABI checks, and no NVIDIA GPU driver in initramfs. The candidate cold-boot result is pending; it is not an SM unlock claim.

### Signed PLM opens fuse aperture; TPC override probe is negative (2026-10-09)

The PLM-only candidate booted as `9006d5c0-9761-4c13-8c09-e3d4d9db4309`. Same-pass logs on BDF03 show pre-exploit `0x210D8=0xFFFFFF8F`, post-exploit `0xFF`, and `0xFF` through sanitization, stock Booter, and GSP-ready. The independent BDF04 control stayed `0xFFFFFF8F`. Both devices reported mailbox0 zero and trace PC `0x7D11`; both still exposed 56 SM. This proves that the appended signed-Booter writer reaches the candidate reconfiguration PLM without breaking the existing SEC2 cleanup, on this driver/GPU pair.

With the PLM open, a guarded host pulse at BDF03 `0x21A40` changed the override from `0` to `1` and restored it to `0`; TPC fuse status `0x21C38` stayed `1`. This only established writable access. The next startup candidate wrote `0xFF` to physical-GPC-indexed `0x21A40` after the PLM readback gate, before GSP initialization. At GSP-ready, the override read back `0xFF`, but the raw TPC status remained `1`. The candidate was limited to BDF03 GPC0; BDF04 remained a control. Both GPUs still reported 56 SM, with no Xid or RmInitAdapter error.

A host replay then wrote `0xFF` to each readable TU102 override slot `0x21A40+4*gpc`, recorded the paired `0x21C38+4*gpc` word, and restored all six original overrides in `finally`. All six writes read back `0xFF`, while all six paired status words remained `[1,2,0,0,0x3F,0]`; restoration returned overrides to `[0xFF,0,0,0,0,0]` and statuses matched their initial values. This does not match the immediate status response expected from the GA100 experiment and makes `0x21A40` insufficient by itself for Turing.

An `O_RDONLY` scan of `0x21A00..0x21A7C` found `BADF5040` at `0x21A00..0x21A3C` on both devices; it found zeroed readable dwords at `0x21A40..0x21A7C` except the active test value on BDF03. It revealed no neighboring readable GPC override register. Stock module hashes were restored in `/lib/modules/7.2.9-cmp50hx/updates`; stock reboot `a9130510-a012-4f39-8430-c12b9b566e16` closed the temporary PLM. The +16 and +72 goals remain unmet.

The post-reboot full audit is now complete: boot `a9130510-a012-4f39-8430-c12b9b566e16`, both GPUs idle at 0%, CUDA reports 56 SM each, stock module hashes match the pre-probe copies, and NIC `enp6s0` still reports WoL `g`. A read-only scan through `0x21C1F` found one GPC-disable word at `0x21C1C` (`0x10` / `0x1`). A run of ones from `0x21BD0..0x21BFC` is present on both cards, but the field role is unknown; it is not evidence of an override. No separate readable GPC-enable override appeared in `0x21A00..0x21C1F`. The per-TPC override writes alone did not change active fuse masks or SM enumeration. The next useful route is to resolve the undocumented GPC-level startup field/initialization, or establish from Turing-specific evidence that GPC disable is fuse-only; do not scale the ineffective `+0xA40` write across GPCs as an unlock.

### GPC0 count-six host initialization probe (2026-10-09)

The next BDF03-only candidate retained the signed PLM open and `0x21A40=0xFF` override. Immediately after the stock Booter returned, it guarded on `0x502608==0x00040005` and attempted a host `GPU_REG_WR32` to `0x00040006`, before GR initialization. Same-pass readback remained `0x00040005`; the raw TPC fuse word remained `1`, and CUDA still reported 56 SM. Thus neither the accepted override field nor a host write to the readable count word changes TU102 topology in this path. This probe did not disturb GSP startup; GPU1 remained a control.

The experiment source was saved at `/home/xrip/tmp/cmp50-fuse-reconfig-tpc0-count6-20261009/probe-source.patch`, and the two-module build succeeded (`nvidia.ko` SHA-256 `6f460116debaad29000a50a918438e283454fd3f5a7954fb21c4106ab63c025a`; UVM unchanged). Stock modules have been restored and stock boot `7121a0dc-e5d3-4fee-a82d-4e2a17fe5d22` checked: both GPUs idle at 0%, 56 SM, WoL `g`, and installed `nvidia.ko`/`nvidia-uvm.ko` hashes match stock. No current-boot probe markers, Xid, or RM initialization failures were found.

### Chained SEC2 write to GPC-disable status (2026-10-09)

A further probe chained a second SEC2 `1F89`/`10AA` write after the verified PLM writer, targeting BDF03 BAR0 `0x21C1C` with zero. The full existing cleanup tail moved by `0x60`; the candidate compiled and booted with SEC2 mailbox0 zero, trace PC `0x7D11`, and the normal cleanup pass. Post-exploit, post-sanitize, and GSP-ready reads all still showed `0x21C1C=0x10`; CUDA stayed at 56 SM. The payload marker proves preparation, while the unchanged readback means no GPC-mask change was observed. Exact execution of the second chain record is not independently acknowledged, so this negative result should not be overstated as proof that a direct SEC2 register write was executed and rejected.

Candidate `nvidia.ko` SHA-256 `db54bc0a89f325f4ba0777231ec493343203ce4735f6b79238c6beba93f7ef9f`; UVM unchanged. Source diff, build log, candidate, and stock backup are under `/home/xrip/tmp/cmp50-fuse-sec2-gpc-mask-write-20261009`. Stock reboot `a7e3549c-fcd5-4360-8f19-345edca43168` closed the temporary PLM. Both GPUs are idle at 56 SM, WoL remains `g`, stock module hashes match, and the current-boot journal has no probe markers, Xid, or RM init failures.

### Fuse-relative override-gate and CTRL_OPT probe (2026-10-09)

A read-only pass checked GA100-relative candidates at the TU102 fuse aperture. On both cards, `0x213F0=0`, `0x21040=0`, and `0x2181C=0`; `0x215C4` matched `OPT_GPC_DISABLE` (`0x10` / `0x1`). `0x21768` was `0` on BDF03 and `1` on BDF04; on BDF04 this matches the observed raw disable bit for GPC2. These cross-generation names are hypotheses; the local TU102 headers do not define them.

The signed-Booter path then set `0x21040=1` and `0x2181C=0` on BDF03. Same-pass logs read back gate `1`, control `0`, and GPC status `0x10`. The candidate wrote `0xFF` to all six `0x21A40+4*gpc` override slots. The raw TPC status remained `[1,2,0,0,0x3F,0]`, GPC status remained `0x10`, and CUDA still reported 56 SM. Thus the candidate gate/control combination did not activate any fused TPC or GPC. It is not evidence that these TU102 offsets have the same roles as the GA100 registers.

The full-floor candidate built as `nvidia.ko` SHA-256 `73237180c286aef8c0540ad7ec0228a1c4e53cd76562dabe675ad3caf41c2fb4`; UVM unchanged. Artifacts and source patch are under `/home/xrip/tmp/cmp50-fuse-full-floor-override-20261009`. Stock reboot `05776e46-1f8c-42a7-acba-d745848b7f47` restored both GPUs to idle, 56 SM, and stock module hashes; NIC WoL remains `g`; no current-boot probe marker, Xid, or RM-init failure.

### PTOP die scale versus ring enumeration (read-only, 2026-10-09)

On both cards, candidate PTOP scale registers returned `PTOP_NUM_GPCS=6` and `PTOP_NUM_TPC_PER_GPC=6`; `PTOP_FS_STATUS=0x3F`. `RING_ENUM_GPC` returned `5`, matching `OPT_GPC_DISABLE` / `STATUS_OPT_GPC` (`0x10` on BDF03, `0x1` on BDF04). This is a direct hardware read showing six GPCs × six TPCs of die scale, with only five GPCs present on the active ring. The earlier cross-generation override candidate left ring and floor-sweep state unchanged. Read script: `.analysis-tmp/90-read-ptop-floor-status.py`. The precise semantics of `PTOP_FS_STATUS=0x3F` have not been validated for TU102.

### Cross-generation override gate probe (2026-10-09)

A separate GA100 audit describes `FUSE_EN_SW_OVERRIDE` (`+0x040`), `OPT_FEATURE_FUSES_OVERRIDE_DISABLE` (`+0x3F0`), `CTRL_OPT_GPC` (`+0x81C`), and per-GPC `RECONF_OVR` (`+0xA40`). This is comparative GA100 evidence, not a TU102 specification. Read-only on both TU102 cards, the corresponding candidate offsets read `0x21040=0`, `0x213F0=0`, and `0x2181C=0`; `0x21A40+4*gpc` was also zero before probes. `0x215C4` matched the GPC-disable word; `0x21768` matched the BDF04 GPC2 raw TPC disable bit. This supports some relative-offset correspondence but does not prove that every register shares the same TU102 role.

The first guarded startup probe set `0x21040=1`, then wrote `0xFF` to GPC0 override `0x21A40`; gate and override read back, but status remained GPC `0x10`, TPC0 `1`, and 56 SM. A later acknowledged SEC2 chain set candidate `CTRL_OPT_GPC=0`, gate `1`, then the host wrote `0xFF` to all six TPC override slots. Same-pass status still showed GPC `0x10`, TPC masks `[1,2,0,0,0x3F,0]`, and 56 SM. Thus this tested cross-generation gate/control combination did not change TU102 fuse/status state. Candidate hashes and logs remain under `/home/xrip/tmp/cmp50-fuse-override-gate-tpc0-20261009` and `/home/xrip/tmp/cmp50-fuse-full-floor-override-20261009`.

Final recovery was verified on stock boot `8e8e01e7-2741-4b60-9c1d-7969428f955c`: both GPUs idle at 56 SM, stock module hashes match, WoL is `g`, and there are no boot-failure logs. No known software or SEC2 write path tried in this work has changed GPC/TPC status. The 72-SM target remains active and unachieved; the next search should focus on TU102-specific topology/ring startup and on the physical status logic, rather than repeating these override writes.

### Acknowledged SEC2 write of the raw TPC mask (2026-10-09)

To verify the second chained writer, a third SEC2 record wrote the candidate PLM back to its stock value after the GPC-mask record. Same-pass readback changed the opened value from `0xFF` to `0x000003EF`; this confirms execution reached a later writer record, though that unexpected readback shows that writing this PLM value does not behave as a plain assignment. The intermediate second record targets BDF03 BAR0 `0x21C1C=0`.

The next build kept the same chain and retargeted that intermediate write to raw TPC-disable word `0x21C38=0`; the third record remained as the chain acknowledgment. After SEC2 cleanup, same-pass raw readback was still `0x1`, the original disabled-TPC bit. GSP reached ready and both cards remained at 56 SM. This is stronger evidence than payload logging alone: a later chained write changed the PLM readback, while the TPC mask target did not change. The attempted TPC mask write therefore did not clear the fuse-derived status in this path.

TPC-mask candidate `nvidia.ko` SHA-256 `faa6b6f65150e52e736f4ea39567555b19e1e78ddb1fe7c7ae798b54c3fd41f0`; UVM unchanged. Source patch, build log, stock backup, and candidate are under `/home/xrip/tmp/cmp50-fuse-sec2-tpc-mask-write-20261009`. Candidate boot `6aa7ac3e-b6e2-4686-bb0c-7e8e5a5d6ecf` still reported 56 SM. Stock recovery boot `64d39aec-f67b-4649-8d8f-ef9acc0a4a89` restored both module hashes, 56 SM, and WoL `g`.

The final recovery check is complete: stock boot `64d39aec-f67b-4649-8d8f-ef9acc0a4a89`; both GPUs are idle and report 56 SM; `nvidia.ko` and `nvidia-uvm.ko` match their original stock hashes; NIC WoL remains `g`; and the current-boot journal has no candidate markers, Xid, or RM initialization failure.

### Stock Turing privilege-ring startup recovered from VBIOS (2026-10-09)

The CMP50HX live ROM contains the ring startup script at `0x8907`, statically reachable through `0x7654 -> 0x7659 -> 0x7664 -> 0x7EB9 -> 0x8907`. Its call at `0x800D` is conditional on the inverse of condition `0x2F`: `R[0x120064]&0x40 == 0x40`. The sequence writes `0x122204=1`, `0x120060=0`, `0x12004C=3`, waits for command bits `[5:0]` to clear, then writes `0x120048=0x503B4B49`, `0x12004C=1`, and `0x122204=2`. Nouveau's `init_condition_time` limits the `0xFF` retry byte here to 100 × 20 ms. The shared ringmaster IP header names commands 3/1 as ENUMERATE_STATIONS/START_RING; Linux's Turing device table uses the gm200 privilege-ring handler, whose GPC count read is `0x120078` and which has no host init callback.

On stock boot `52c406a5`, both cards now read `RING_COMMAND=0`, `RING_START_RESULTS=1`, `RING_DATA=0x53`, `RING_STATUS=0xB58`, and `RING_ENUM_GPC=5`. Since `0xB58&0x40` is set, VBIOS condition `0x2F` is true and the following `NOT` skips the call at `0x800D`. This ring sequence is a fallback run only when the earlier firmware has not set that status. Replaying it after GFW cannot recreate the initial GPC ring or pass the fixed GPC-disable state; the earlier GFW/DEVINIT producer of `RING_STATUS` is the next path to trace.

The RTX2080Ti NVGI transport ROM initially misparsed in nvbios. Its first PCI ROM bank is at file offset `0x28600`, with a valid BIT header at relative `0x1B0`; extracting `0x28600..0xA1600` yields the `0x79000`-byte PCI bank. Its ring script `0x87DB` has identical register writes and data, differing only in condition-table index. The comparison is reproduced by `.analysis-tmp/91-analyze-vbios-ring-init.ps1`. This supplies an actual Turing startup sequence, rather than an Ampere register guess.

A BDF03-only candidate applied the earlier gate/CTRL/TPC overrides, then replayed that stock ring sequence before GSP startup. It completed with command zero and connectivity result `1`, but ring count remained `5`, GPC disable status `0x10`, and CUDA count `56`. Candidate boot `c3819e9a-f02f-4acd-8e4d-9d9364554803`; `nvidia.ko` SHA-256 `7ce15ee27f0528a29cdd882f71e809e0ec2cddedf5046207325e63fa00c02853`. The driver source was restored from its pre-probe backup after saving the artifact; stock reboot `9fa9a6c2-f0cb-4d92-a3a9-c594e55e3cd7` restored module hashes and 56 SM.

### PTHERM active-GPC mask and ring startup test (2026-10-09)

At CMP VBIOS `0x80E9..0x80F9`, `COPY_NV_REG` copies `(~R[0x21C1C])&0x3F` into the low six bits of `R[0x206F0]`. The register lies in the PTHERM aperture; its precise function remains unknown and it must not be labeled as the physical GPC steering map. Read-only hardware gave `0x2F` / `0x3E`, matching the two active masks. A host write to the full-six-GPC mask `0x3F` at the same early ring-startup window was ignored; ring enumeration still passed with five GPCs.

The next candidate used the already verified signed SEC2 writer for `0x206F0=0x3F`. This write took effect: same-pass readback was `0x3F`, and it persisted through GSP-ready. The stock ring re-enumeration/start still completed with result `1` and count `5`; GPC0's count remained `0x00040005`, and both cards remained at 56 SM. Thus a real change to this mask plus normal Turing ring startup did not bring the missing GPC onto the ring. Candidate boot `d6fa32a6-d308-4f18-ac8a-b4895bc6f6af`; `nvidia.ko` SHA-256 `55ac555540af73fef9bec3e8e24d3bea7373ec79603b6b441c5c0f869671eb5d`; artifacts and stock backup under `/home/xrip/tmp/cmp50-sec2-ptherm-ringmask-20261009`. Stock recovery boot `52c406a5-4ff5-447f-b84b-6baabc101af1` restored PTHERM masks `0x2F/0x3E`, original module hashes, 56 SM, and WoL `g`.

An offline bounded RISC-V LUI/ADDI search in the exact GSP ELF found `0x120078` only in a register-address classifier (`0x5205A98`), alongside `0x120070` and `0x120074`. This is a read/access classification path, not the ring initializer. No direct materialization of `0x206F0` or the ring command/data registers was found by that bounded scan; indirect or table-driven accesses remain possible. Reproduction: `.analysis-tmp/96-find-register-materialization.py`.

The SEC2-PTHERM probe has now been recovered fully. Stock boot `52c406a5-4ff5-447f-b84b-6baabc101af1` restored exact module hashes, idle GPUs at 56 SM, and WoL `g`. Direct read-only recovery values were PTHERM mask `0x2F`/`0x3E`, ring count `5`, PLM `0xFFFFFF8F`, override gate `0`, CTRL_OPT candidate `0`, TPC override `0`, and the original GPC-disable masks. No current-boot Xid, RM init failure, or probe marker was found.

### VBIOS firmware address relocation and clear PreOS images (2026-10-09)

Linux Nouveau's `nvbios_addr` relocates virtual pointers beyond the legacy ROM into the first type-`0xE0` image: subtract `image0_size`, add `imaged_addr`. The live CMP image has legacy size `0xF800`, EFI size `0x11000`, and first E0 base `0x20800`. BIT-p pointer `0xF954` therefore maps to actual file `0x20954`; the old nvbios output treated EFI bytes at `0xF954` as a Falcon table. The corrected table is version 1, header/entry size 6, 16 entries. This fixes the firmware directory analysis; existing low-address legacy scripts remain valid.

FWSEC (type `0x85`) is at physical ROM `0x3F1E4`: descriptor v2/size `0x3C`, payload `0x9DF0`, IMEM `0x9A00`, secure IMEM offset `0x400` and size `0x9600`, DMEM `0x3F0`. The secure region entropy is 7.9945 bits/byte, so raw Falcon decoding of that protected region is not a valid analysis method. The RTX2080Ti descriptor has the same layout but different protected payload bytes. The corrected inventory is reproduced by `.analysis-tmp/105-report-vbios-firmware-directory.py`.

Two other entries have clear Falcon code: type 1 (PreOS on the Linux gm200 loader) at physical `0x26178`, IMEM `0x5600`, DMEM `0x5D4`; type 8, application identity not yet recovered, at `0x4BC80`, IMEM `0x26C0`, DMEM `0x438`. Both Falcon entries target PMU. The official NVIDIA BIT specification and Envytools source identify the `p` token as the Falcon ucode table and list only PreOS (`0x01`) and DEVINIT (`0x04`) Falcon application IDs; they do not identify type 8. Local code, data, and FUC6 disassemblies are archived under `.analysis-tmp/vbios-firmware/`. Type 8 contains binary table-format strings and accesses GPU register space through a `0x14000000` DMEM aperture; it calls generic I/O readers and writers, but there is no direct literal reference to GPC/TPC fuse masks. Its table-driven role remains to trace.

The clear PreOS helper at Falcon PC `0x9B9` reads `0x206F0` when a thermal sensor index is above 3; a zero mask forces sensor index 0. It then reads `0x20460 + 4*sensorIndex`, extracts/sign-extends a temperature field and returns it shifted by eight bits. Its callers are PC `0x85F` and `0x873`. This demonstrates a thermal-sensor role for the mask, not a block-enable operation. The SEC2 write changed the mask to `0x3F`, and the following ring re-enumeration still found five GPCs. The next offline trace is the clear type-8 PMU table-processing path and the earlier GFW/devinit code.

### PreOS and type-8 Falcon comparison (offline, 2026-10-09)

The corrected BIT-p table shows both type-1 PreOS and type-8 firmware target PMU (`target ID=1`). Type-8 code is `0x26C0` bytes and its SHA-256 exactly matches the stock RTX 2080 Ti type-8 code (`c3352b8c10bfbfebff81c3e0736641e4f835145c0f1511d9a988bb44b1e508ee`). Its `0x438`-byte DMEM differs in 13 bytes at offsets `0x29`, `0x2BC`, `0x2C1`, `0x2C5`, `0x2C9`, `0x2CC..0x2CD`, `0x2D0..0x2D1`, `0x2D8`, `0x2E0..0x2E1`, and `0x2E4`; these are confined to data, not its code. Their field roles are unknown. The PreOS code is `0x5600` bytes on CMP50HX versus `0x55E8` on the RTX ROM, with different hashes. The PreOS DMEM is `0x5D4` versus `0x5A8`; its first ten dwords differ at word1 (`0x5A4`/`0x578`) and word6 (`0x1E09`/`0x1E07`, the GPU device IDs). These firmware differences have not been mapped to GPC/TPC setup. The open driver's FWSEC consumer enumerates BIT-Falcon entries but explicitly selects only app IDs `0x05`, `0x45`, and `0x85`; it does not identify who launches app 8. The comparison is reproducible with `.analysis-tmp/106-compare-pmu-dmem.py`; binary outputs and corrected inventories are under `.analysis-tmp/vbios-firmware/`.

The type-1 PreOS PMU image enters at Falcon PC `0x08`, jumps to startup PC `0x00A9`, and there calls `0x4681`, `0x5324`, and `0x524F` in that order. The only direct candidate GPC-adjacent address found in the PreOS code remains `0x206F0`, whose caller/use decodes to thermal-sensor selection (`0x9B9`). The different CMP/RTX PreOS code sizes and IDs have not yielded a GPC/TPC register write or a different ring sequence. This local FUC6 trace is separate from the GSP RISC-V IDB; do not assign these Falcon PCs to GSP functions.

The PMU-targeted type-`0x82` and type-`0x83` images have readable wrappers below IMEM PC `0x200`; the descriptor marks later IMEM secure. Type 82's `0x2400`-byte code is identical on CMP50HX and RTX2080Ti. Its SHA-256, rechecked against the original ROM and extracted binaries, is `01e886a7b271237e96da0d3101da4c82de072d1a0ba11bee981ff90e065bea9f`; the previously recorded `32ff8865...` hash was incorrect. Extracted binaries are under `.analysis-tmp/vbios-firmware/`. The old `*-full.fuc6.txt` listings omit the crypto feature and are not sufficient to interpret the clear wrapper.

### PMU type-82/type-83 authentication wrapper: crypto-mode correction (2026-10-09)

The previous external-memory handoff interpretation was wrong: the unread instruction at PC `0x18`, bytes `f4 3c 02`, is `cxset 0x2` when Envytools is run with `-F crypt`. This redirects the following XFER operations through SCP crypto mode. The high operand word `6` identifies crypto register `$c6`, rather than the ordinary external-DMA size code. The source is a 16-byte authentication value. `$xdbase` and `$xtargets` do not supply the destination for this crypto-mode operation; searching for an external consumer on this basis was a false lead. The apparent 256-byte alignment discrepancy is therefore removed. Primary references: [Envytools Falcon decoder](https://github.com/envytools/envytools/blob/master/envydis/falcon.c) and the original researcher’s [Falcons over the Horizon](https://hexkyz.blogspot.com/2021/11/je-ne-sais-quoi-falcons-over-horizon.html), whose authentication wrapper uses the same `cxset(2)` / `xdst` / `xdwait` / `$cauth` sequence. The cross-Falcon crypto semantics are an inference supported by the exact Turing sequence and descriptor match.

Type 83 chooses CMP50HX DMEM `0x300` or `0x310`, and RTX2080Ti DMEM `0x2D0` or `0x2E0`, according to `I[0xC08]` bit 20. No live value of that bit was captured in this pass, so a runtime choice must not be claimed. The first slot contains a distinct 16-byte value (`b5fa9e83b52b904563cd6068153eb339` on CMP, `6057af37ae40335dd1965d3cafd434d2` on RTX); the second contains the common `ff0000000000000000000000000000ff` placeholder. After the `$c6` load, PC `0x53` writes `$cauth=0x16020002` (the prior `0x16020000` value omitted the low `2`), then calls PC `0x200`. Its base field `2 << 8 = 0x200` and size field `0x16 << 8 = 0x1600` match the secure IMEM interval in both ROM descriptors. Provisional wrapper name: `pmuLoadHsAuthSignatureAndCall_inferred`, entry PC `0x0E`; useful variables are `signatureSlotBit20`, `signatureDmemOffset`, `cryptoRegisterIndex`, and `codeAuthDescriptor`.

Type 82 has the same crypto/auth wrapper: DMEM signature slots `0x80/0x90`, `$c6` destination, and `$cauth=0x22020002`, matching secure IMEM base `0x200` and size `0x2200`. The first signature and complete code image match across CMP and RTX. These wrappers establish authentication setup; they expose no GPC/TPC/ring initialization. Their protected bodies may perform other work, which remains unknown. The apparent `XDST` at type-83 PC `0x8B5` lies inside the protected region and its raw decode is not reliable evidence. Reproduction: `.analysis-tmp/107-trace-pmu-auth-wrapper.py`; crypto-enabled clear listing: `.analysis-tmp/vbios-firmware/cmp-pmu-0x83-clear-crypt.fuc6.txt`.

The open NVIDIA FWSEC selector in `kernel_gsp_fwsec.c` keeps only license app `0x05`, debug FWSEC app `0x45`, or production app `0x85`; it does not launch `0x82` or `0x83`. The Turing host Falcon helper found in `kernel_falcon_tu102.c` configures `FBIF_CTL.ALLOW_PHYS_NO_CTX` and clears `FALCON_DMACTL`; this host-side FBIF/DMA access setup does not identify `$xdbase`/`$xtargets`. The GSP VBIOS helper reads PROM but exposes no type-`0x82`/`0x83` app launcher. These PMU-targeted entries therefore enter through an earlier or protected firmware path, which remains unidentified.

### Clear PMU type-8 boot-script initialization route (2026-10-09)

The type-8 descriptor has no secure IMEM interval. Its application-interface table is at DMEM `0x70`, with header `{version=1, headerSize=4, entrySize=8, entryCount=2}`. Both entries have ID `1`, pointing to DMEM `0x2B0` and `0x1C`; the duplicate ID's meaning remains unknown. The format matches the public `FALCON_APPLICATION_INTERFACE_HEADER_V1` / `ENTRY_V1` definitions in `kernel_gsp_frts_tu102.c`. The records point to input configuration, not an SM mask.

Several type-8 DMEM fields now match the CMP ROM's BIT-I initialization pointers exactly:

| PMU DMEM field | On-disk value | Independently matched ROM meaning |
|---|---|---|
| `0x2BC` | `0x465C` | BIT-I `+0x14`, contiguous devinit tables |
| `0x2C4` | `0x762C` | BIT-I `+0x18`, contiguous boot scripts |
| `0x2C8` | `0x7654` | Boot-script descriptor's initial script PC |
| `0x2D8` | `0x46A0` | BIT-I `+0x06`, condition table |
| `0x2E0` | `0x4BA4` | BIT-I `+0x0A`, I/O flag-condition table |

BIT-I is version 1, length `0x24`, at ROM `0x293`; its contiguous devinit-tables size is `0x806`. The default input block at DMEM `0x1C` supplies tables DMEM base `0x440` (`+0x08`) and scripts DMEM base `0xD00` (`+0x0C`). These lie beyond the initial `0x438`-byte DMEM firmware image, so the startup path expects extra data staged by the loader. The fields must not be interpreted as physical GPC counts or active-TPC masks. Source for BIT-I field roles: [NVIDIA BIT_NVINIT_PTRS specification](https://nvidia.github.io/open-gpu-doc/BIOS-Information-Table/BIOS-Information-Table.html#_bit_nvinit_ptrs).

The clear Falcon call path is `0x1FA2` -> `0x14AC` -> `0x1453` -> `0x12FB`. Startup reads `scriptsDmemBase` from `D[0x1C+0x0C]`, saves it at DMEM `0x2EC`, and calculates `bootScriptHeaderDmem = scriptsDmemBase + read16(scriptsDmemBase+2)`, saving that at `0x434`. Routine `0x14AC` loads the descriptor's `+0x0C` dword as the script PC. In the stock ROM, boot-script base `0x762C`, header offset `0x10`, and descriptor `+0x0C` map to ROM `0x7648`, whose value is `0x7654`. Routine `0x1453` builds the interpreter context with this PC, descriptor `+0x08` ROM base `0x762C`, and the range limit, then enters `0x12FB`. Provisional names: `pmuDevinitStartup_inferred` (`0x1FA2`), `pmuRunInitialBootScript_inferred` (`0x14AC`), `pmuBuildInitScriptContextAndRun_inferred` (`0x1453`), and `pmuInterpretInitOpcodes_inferred` (`0x12FB`).

This ties the clear PMU path to the same root `0x7654` already traced through `0x7659 -> 0x7664 -> 0x7EB9 -> 0x8907` ring fallback. It gives a concrete next path for block-init and reset conditions before ring enumeration. The staged PMU buffers and execution have not been captured live, so this is a static expected-startup trace, not evidence that replaying the root will enable the missing blocks. No hardware write or probe was performed in this pass.

### Per-GPC boot handshakes and shadow-bank audit (2026-10-09)

The CMP boot script at `0x7EB9` has six GPC-specific call guards. Conditions `0x65..0x6A` test `R[0x21C1C] & (1 << gpc) == 0`. They call `0x897F`, `0x89AB`, `0x89D7`, `0x8A03`, `0x8A2F`, and `0x8A5B`, respectively. Each callback operates on `0x1E0200 + 0x400*gpc`: condition `0x0B+gpc` expects bit `0x40000`, and a bounded six-attempt retry sets bits `0x180`, waits 5, clears bit `0x100`, and waits 10 when the condition is false. The precise TU102 register name and the TIME unit remain unconfirmed; use provisional name `vbiosGpcReadyRetry_inferred`, not a claimed PLL enable operation. The two local RTX TU102 images (`MSI.RTX2080Ti.11264.200203.rom` and `274529.rom`) have no matching callbacks in their decoded legacy script paths. This is a ROM difference, not proof it is a CMP restriction or an unlock mechanism. Reproduction and normalized command/call-guard records: `.analysis-tmp/109-analyze-gpc-init-script.py` and `109-gpc-init-script-comparison.json`.

Read-only hardware observations on stock boot `52c406a5-4ff5-447f-b84b-6baabc101af1` found all five active GPC handshake registers at `0x00050001` on each card. BDF03's missing physical GPC4 (`0x1E1200`) returned `0xBADF2024`; BDF04's missing physical GPC0 (`0x1E0200`) returned `0xBADF2020`. Those BADF values are invalid status responses; their bit 18 must not be interpreted as "ready". The ring still enumerated five GPCs and the disable masks were `0x10` / `0x01`. Therefore the stock script skips those physical GPCs, while a host read of their handshake registers does not reach valid register state. This does not by itself distinguish power gating, privilege/routing restrictions, or irreversible hardware disable. Probe `.analysis-tmp/108-read-gpc-startup-state.py` opens BAR0 `O_RDONLY` and maps `ACCESS_READ`; no writes, driver reloads, or CUDA workload are involved.

All three ROMs also clear six-word banks at `0x21838..0x2184C` and `0x219BC..0x219D0`. The first bank matches the relative `0x838+4*index` writer now named `graphicsManagerApplyTpcDisableOverrides_GA100_inferred`; both banks read all-zero on both cards in the current stock boot. This motivates mapping their TU102 field and gate semantics, but does not support writing `0xFF` as an enable mask. The GSP routine combines the active-unit mask with existing override words and rebuilds a software disable mask to fit a target count. The complete selector audit below binds this routine for GA100 index42 and a no-op for TU102 index37; bank address overlap alone does not establish TU102 compatibility.

The override routine's slot `+0x1F0` method at `0x52F55E4` had been merged into the preceding `sub_52F537C`. Assembly proves an independent prologue and bounded body at `0x52F55E4..0x52F56CB`, followed by a new prologue at `0x52F56CC`; no earlier direct branch crosses either boundary. The IDB now separates all three methods and names the mapper `graphicsManagerGetGpcOverrideIndexFromResource_inferred`. It validates a GPC-domain index, reads resource-view offset `4*index`, extracts bits 16..20, and writes the resulting override-row index through its output parameter. Writer names `pFuseIdList` / `fuseOverrideIndex` were corrected to `pGpcIdList` / `gpcOverrideIndex`. Resource origin and the active-mask input still need tracing, and remaining HexRays allocation/float-return artifacts must not replace assembly evidence. No activation write was justified by these observations.

Post-read checks returned `0 0000:03:00.0 56 SM` and `1 0000:04:00.0 56 SM` through CUDA `cuDeviceGetAttribute` without creating a CUDA context. Current-boot kernel journal query for `NVRM: Xid|RmInitAdapter` returned no entries. The final scoped snapshot, including BADF-aware status handling and both zero-valued shadow banks, is `.analysis-tmp/108-gpc-startup-and-fuse-banks-result.json`. The IDB stores the external VBIOS aliases and observations in `$ cmp50hx.vbios_gpc_handshake` and saves the corrected GSP function boundaries, parameters, and comments.

### NVOC selector, active-mask input, and disable-budget proof (2026-10-09)

The matching `generated/g_chips2halspec_nvoc.c` assigns **NVOC HAL index 37 to TU102** (`arch=0x16, impl=2`) and **index 42 to GA100** (`arch=0x17, impl=0`). Hardware implementation 2 is not NVOC index 2. Earlier constructor comments that used hardware implementation bits as its selector were incorrect. A static instruction trace of the current GSP ELF (SHA-256 `c10c2866e360154e822087957bc4269168e44f8d45922110e67fd751355806f9`) through both method-table initializers, with RM HAL index 3, gives:

| GraphicsManager slot | TU102 index 37 | GA100 index 42 |
|---|---|---|
| `+0x120` | `0x52F47B4`, GPC-mask getter | same |
| `+0x128` | `0x52F4A00`, raw-fuse active-TPC getter | same |
| `+0x1E0` | `0x595FCB0`, assertion stub | `0x52F9810`, target-count policy |
| `+0x1E8` | `0x5950A1C`, returns zero/no-op | `0x5306CCC`, TPC disable-mask builder |
| `+0x1F0` | `0x52F4620`, logical-to-physical GPC mapper | `0x52F55E4`, resource-derived override index |
| `+0x1F8/+0x200` | `0x5306614/0x530663C` | same |

Full index 42 and index 10 share low-five-bit value 10 but select different writer slots; a low-bit comparison without its bucket is insufficient. Trace artifact: `.analysis-tmp/110-trace-shadow-override-hal.py` and `110-shadow-override-hal-result.json`. The method table is simulated from the exact ELF with source-defined indices; it is not a live GSP object dump. IDA names now identify the builder as `graphicsManagerApplyTpcDisableOverrides_GA100_inferred` and its policy callback as `graphicsManagerGetOverrideTargetCount_GA100_inferred`.

Assembly at `0x5306E60..0x5306E80` calls slot `+0x128` with the mapped GPC row and an output mask pointer. The shared getter reads relative `0xC38+4*gpc`, complements the raw disabled bits, and limits the result by the TPC capacity. The builder reads the old shadow word at relative `0x838+4*row`. At `0x5306EA4` it forms `availableTpcMasks[row] = currentActiveMask | oldDisableMasks[row]`; `0x5306EE0` stores that union before its popcount/budget loop. A fresh `newDisableMasks` array starts at zero, and the loop removes available bits while adding them to the new disable mask until the target count is reached. Thus it can undo prior software disables, but does not introduce any bit absent from both starting masks. The existing live shadow words are zero, so no old disable bits are available to restore through this mechanism. This is a separate software-disable builder, **not** the upstream GA100 `0x820A40` reconfiguration writer; it does not prove that all hardware reconfiguration or physical recovery is impossible.

The target-count callback reads GPU policy/capability fields and `modeSelector=(modeFlags>>2)&7`. Its upstream field roles remain unnamed; the verified fact is its use as the builder's count budget. TU102's slot points to an assertion stub, so transplanting only the GA100 builder pointer would leave an invalid target-count callback. The common `+0x1F8/+0x200` methods replace their manager argument with `Gpu+0x1E08` and tail-call `0x5057AC8` / `0x5058090`. The first helper is feature-gated by GPU/object bytes and computes a contiguous mask from a population count; it is not presently evidence of global hardware activation. The second entry is still merged into the first method's IDA range and needs its own boundary audit before decompilation.

### Verified outer-unit15 consumer and function10 error path (2026-10-09)

The incoming copy routine passes a descriptor to target`0x6DCA` (candidate file`0x6ECA`): descriptor byte1 comes from the copied record's byte`+8`, and descriptor pointer`+4` points to that nested message at record`+8`. The consumer validates buffer relationships, routes saved unit15 to target`0x7489`, unit9 to`0x73DA`, and other units through a separate path. This is actual outer-unit ownership evidence, not merely a comparison pattern.

The unit15 handler at target`0x7489` (candidate file`0x7589`) resolves the inner RPC buffer and reads its function byte`+2`. Function10 selects a24-byte RPC length; record validation adds20 bytes for the surrounding layers. However, the subsequent operation switch implements other selected functions and routes10 through its default case. That case sets firmware status1 and writes it to the inner reply byte`+5`; no mapped register read occurs on the inspected function10 path. `.analysis-tmp/140-pmu-unit15-function10.py` checks the exact ownership, length-selection, default-branch and status-store instruction bytes.

This closes the **stock reference** unit15/function10 candidate as a register-read implementation: its size is recognized, while its operation returns a default error. It agrees with the unsupported TU102 GPU callback/capability initializer. The live cached-page matches identify the reference firmware family, not every byte of the current running image; no hardware request was sent to claim runtime execution of this error path. A diagnostic implementation would require a scoped firmware change or another verified execution mechanism. Forcing the software capability flag alone would not create the missing operation.

External Falcon aliases now include the record consumer, unit15 dispatch/validation, and the default response path. They were saved in IDB netnode metadata rather than assigned to GSP RISC-V addresses. No remote register/firmware/driver/boot state changed. The next direction is a justified diagnostic firmware or SEC2 read path, with signature/staging/recovery checked before deployment; the missing16 SM are still not activated.

### Inbound slot-prefix copy and header-layer evidence (2026-10-09)

The paired XDLD wrapper has a verified encoded call at physical image`0x6DD5`. Its caller calculates a2KiB slot address plus`0x200`, fetches8 bytes to a local prefix, reads16-bit fields at prefix`+4/+6`, and checks/reserves the local range through target`0x2F8A`. A second XDLD call at image`0x6E0C` fetches the length from prefix`+4` to local destination `prefix.u16_at6+0x100`. The external offset is carried from the same slot base; it is not shown advancing by8. Post-copy logic examines destination byte`+8`, with special branches for values3/6, then advances queue indices.

Exact call/prefix-load bytes are checked by `.analysis-tmp/139-pmu-inbound-prefix.py`. Existing validated PIO snapshots at DMEM`0x100` contain first word3, candidate length168, candidate local-pool offset0, and following four bytes`13 0c 01 1b` on BDF03. BDF04 has first word`0xF`, the same candidate length/local offset, and following bytes`13 0c 01 17`. These are consistent with a prefix followed by a classic message header, but execution-time association with the decoded caller is not observed. The script reports the actual bytes per card rather than treating the consistency as proof.

Other incoming-call windows include larger fixed-size copies and data-block transfers, so their shared wrapper alone does not identify an RPC handler. One arbitrary window start produced a mid-instruction decode and was discarded for interpretation; assertions rely on known call/load anchors. Next work follows this caller's returned buffer and its consumer, preserving the prefix-versus-message distinction. No new remote command, PIO operation, firmware change or driver change was made in this pass; this analysis uses the prior validated snapshots.

### Common PMU DMA direction and inbound-path correction (2026-10-09)

The full function-aligned decode of target`0xE7E` (candidate file`0xF7E`) establishes a two-direction DMA helper. Inputs are local address`r10`, descriptor`r11`, external offset`r12`, size`r13`, and direction byte`r14`. It checks the local address/extent against`0x6000`, loads descriptor words0/4 as a base pair, and extracts target-selection bits from word8. It saves/restores `$xdbase`, `$xdbase1`, and `$xtargets`, loops over transfers, then waits with XDWAIT before return. Descriptor memory-target semantics remain unresolved.

Instruction offset`+0x12B` branches when the saved direction byte is zero to the XDST path; nonzero takes XDLD. Thus wrapper`0xFF0`/caller`0x21D6` selects **local-to-external publication**, not inbound request retrieval. This corrects the earlier assumed direction of the slot-address candidate. Paired wrapper`0x1003`/caller`0x21E4` selects external-to-local retrieval. Reproduction `.analysis-tmp/138-pmu-dma-direction.py` verifies the exact branch/XDLD/XDST bytes in the hashed reference.

Nineteen encoded-call candidates for inbound wrapper`0x21E4` were found in the candidate code extent. These still need instruction/control-flow verification and unit ownership; byte-pattern presence is not a command API. The next concrete trace follows inbound callsites and their data consumer instead of the outbound slot-publishing path. No RPC, PMU reset or firmware replacement was performed in this pass; probe137's restored-index/56-SM checks remain the actual hardware evidence.

### Live PMU transfer descriptor and payload-wrapper trace (2026-10-09)

The candidate slot path calls target`0x21D6`; candidate file offset`0x22D6` (application offset added) is a clean wrapper. It rearranges arguments, supplies DMEM descriptor pointer`0x1B74`, and calls target`0xFF0`. Candidate file offset`0x10F0` wraps common target`0xE7E`, passing a zero direction-like byte and a stack byte set to1; the adjacent wrapper passes a direction-like byte1. The exact descriptor semantics and transfer direction remain to be verified in the common helper.

The path's later target`0x2F8A`, candidate file`0x308A`, checks32-byte alignment, address<=`0x7FF`, and end<=`0x800`, then manipulates size/block calculations. This is memory-range bookkeeping evidence, not a proven RPC unit dispatcher. It must not be used to assign unit15 ownership.

Read probe137 captured DMEM`0x1B40..0x1BFF` through the already checked typed32-bit PIO port3, restoring the exact original index. On stock boot`821390d4-5b5f-4888-ac1e-af6205853df1`, both cards returned the same descriptor-region words at`0x1B74..0x1B90`: `[0x04000000,0,0x202BCD00,0x3000,0,0x39D4,0x2ECC,0]`. These values are observed fields, not yet named physical addresses or a complete queue ABI. Snapshot: `.analysis-tmp/137-pmu-transfer-context.json`; reader `137-read-pmu-transfer-context.py`.

Post-read census `137-post-context-census.json` confirms the same boot and56 dispatched SM on each card in all three passes. No current-boot Xid/RM initialization error was found; both reported zero allocated CUDA memory after the read. No payload was enqueued, PMU image replaced, driver changed, or reboot performed. Only the PIO read-index control was temporarily changed and restored.

The next concrete path is common transfer helper target`0xE7E` and the callback consuming the retrieved data. External Falcon aliases and live descriptor evidence were saved in IDB netnode metadata; GSP RISC-V addresses were not reused for these firmware PCs.

### Corrected outer-unit search and firmware slot-index candidate (2026-10-09)

`.analysis-tmp/136-scan-pmu-outer-unit15.py` inspected262 range/model combinations for a byte0 load near comparison15. Four model-specific matches reduce to two physical sites. The resident site at image`0x3173` compares the byte with15 using an above/range branch, then computes `((otherByte<<4)+value)<<11 + 0x200` and calls a transfer helper. This is consistent with a16-entry/2KiB slot-address calculation, not proof of unit15 selection. Its following helpers consume16-bit fields at offsets4/6. The other site includes packed-bit tests and likewise has no established unit ownership.

This links the firmware search to the previously traced GSP modulo16 producer and <=2048-byte transfer geometry, but does not prove the complete shared-buffer ABI or select a register-read handler. The next concrete path is the slot payload-read/copy helper and its subsequent callback, including any classic outer-envelope handling. Direct equality/range comparisons with15 must not be taken as unit registration without data-flow proof. Evidence was saved in the IDB; no command was enqueued or remote hardware state changed.

### Conditional PMU transports and outer-header correction (2026-10-09)

The PMU construction range has two transport branches, controlled by byte`PMU+0x56E`. The previously traced constructor `0x59E61A8` is used when that byte is nonzero. When zero, constructor `0x59E5D70` creates an alternate object. Thus the prior “canonical” sender description applies to one verified interface, not a measured live TU102 transport selection. The live flag has not been captured; no branch selection should be inferred solely from the existence of a method table.

The zero-flag branch uses interface table`0x4051C00` and complete-object table`0x4051BE8`. Interface send/receive slots`+0x30/+0x38` point to thunks`0x59D6434/0x59D6460`, each adjusting the interface pointer back8. Complete-object slots`+0x68/+0x70` select sender`0x57C3BA0` and receiver`0x57C4DAC`. The nonzero branch retains the already verified tables`0x404E9D0/0x404E9B8` and sender/receiver`0x57B213C/0x57C479C`. Reproduction: `.analysis-tmp/135-pmu-transport-branches.py`.

The alternate send path builds a classic outer message header: byte0 derives from the inner RPC unit byte1, byte1 is12, byte2 is1, and byte3 is the allocated sequence. Its receive path tests outer byte0 against15 in a special case. Therefore a firmware byte1 access may concern the outer message length, exactly as the resident candidate did; it must not automatically be interpreted as the inner16-byte RPC unit field. Payload transfer, shared buffers and unit registration remain to be traced.

Receiver entry`0x57C4DAC..0x57C5A68` was defined separately from the earlier merged range; it has its own stack prologue and is directly selected by this alternate vtable. Metadata aliases distinguish the two transports. No live selection, supported register-read command, or SM activation is claimed. No request, PMU reset, driver change, remote register write or reboot occurred in this pass.

### PMU unit-dispatch candidates and transport boundary (2026-10-09)

`.analysis-tmp/134-scan-pmu-unit-dispatch.py` inspected262 code-range/model combinations for a byte load at `+1` near an indirect call. Four model-specific matches reduce to two physical sites. The resident-code match at image`0x1223` rounds that byte as `(value+3)&0x1FC`, then uses callbacks from context fields`+0xC/+0x14`. This is length/allocation/queue processing evidence, not a unit-to-handler index. The other match contains packed-bit operations and does not establish RPC unit ownership.

The concrete GSP queue writer `0x57AC448..0x57AC6CC` validates length<=2048, acquires queue state, reads a modulo16 producer index from the register address at queue params`+0xC`, and delegates the data/length to backend interface slot`+0x30`. It increments the producer only after successful backend transfer. Its body does not itself prove whether an outer envelope is added by the backend.

Transport construction `0x59E6050` stores the supplied queue-parameter pointer at complete-object`+0x9C0` and initializes per-unit tracking bytes. Thus the next concrete ownership path is the queue backend and its transfer callback, rather than treating the resident length byte as the16-byte RPC header's unit byte. No dispatcher or unit15/function10 implementation is verified by this scan. Evidence and parameter roles were saved in the IDB; no queue entry, firmware change, register write or reboot occurred.

### Candidate PMU function dispatch and callee-coordinate check (2026-10-09)

The identified PMU reference was decoded over the resident range and130 code ranges in both file-offset and application-relative models. `.analysis-tmp/133-scan-pmu-function-dispatch.py` inspected262 ranges for a byte load at structure`+2` followed by comparison with10. Four model-specific matches reduce to two physical switch sites, in code ranges63 and81. This pattern does not identify the structure as an RPC header or assign unit15 ownership.

The range63 comparison branch reaches physical image offset`0x2B7A4` and calls virtual target`0x2B9CA`; its function8 branch calls`0x2B85B`. Reading those targets directly as file offsets produced mid-instruction/unknown starts. Adding the application offset`0x100` yields clean candidate entries at`0x2BACA` and`0x2B95B`. The former validates descriptor/type bytes; the latter contains a conversion helper sequence and writes a value through an output pointer. Neither is established as the address-bearing PMU RPC. The cleaner starts support the application-relative callee hypothesis, not a complete runtime virtual-tag map.

The range81 function10 branch at physical`0x3A42A` calls target`0x46AFF`; candidate file offset`0x46BFF` yields a clean leaf. It loads a word from its input`+0x10`, passes an output pointer`+0x14`, and calls another helper. That direction differs from the GSP read candidate (address at`+0x14`, result at`+0x10`), so it cannot be treated as the desired handler from this evidence. Unit ownership and complete helper semantics remain unknown.

No supported register-read command is proved and no command was submitted. The next concrete path is unit-registration/dispatch ownership, with application-relative call coordinates checked before assigning meaning to code. External Falcon offsets and tentative aliases were recorded as IDB netnode metadata, without assigning them to GSP RISC-V functions. No remote hardware state changed.

### PMU mapped-aperture handler scan (2026-10-09)

The identified default PMU reference was scanned at instruction-aligned MOV32 anchors containing mapped-aperture base `0x14000000`, below candidate code limit `0x52600`. Each anchored96-byte forward window was decoded with Envytools FUC6/crypto mode; no guessed executable entry point was used. Reproduction: `.analysis-tmp/132-scan-pmu-mapped-reads.py`.

The scan found107 anchors and19 windows with accesses at structure offsets`0x10` or`0x14`; six contained both. Inspection did not establish the required operation of loading the RPC address from packet`+0x14`, reading that mapped register, and storing its result at packet`+0x10`. Several windows instead calculate fixed/per-instance register addresses and contain writes, loops or cross-function tails. They are not safe read-request handlers to invoke.

This is a narrow forward-window scan, not a complete negative proof: caller-supplied addresses, helper calls, synthesized constants, prior instructions and dispatch ownership remain untraced. Firmware support for unit15/function10 is still unproved. The next concrete analysis is the unit/function dispatcher and its helper calls, rather than forcing capability flags or submitting an unknown packet. Evidence and limits were saved in the IDB; no remote GPU/PMU state changed.

### Packed PMU read-capability setters and TU102 initializer (2026-10-09)

The earlier byte-store search missed two packed writes. `0x57CBF70` in `0x57CBDF4` and `0x57CC684` in `0x57CC4FC` store halfword `0x0101` at PMU offset`0x576`, setting bytes`0x576/0x577` together. Both methods initialize many capability bytes and are selected through PMU HAL slot`+0x328`. This is why the absence of a direct byte store did not establish absence of a setter.

The exact TU102 index37 trace of the PMU table selects `+0x328=0x59D5400`, a return86 unsupported stub, rather than either packed setter. Combined with the independently verified unsupported GPU read slot, the stock software path does not establish availability of the candidate RPC. Script `.analysis-tmp/131-pmu-read-capability.py` reproduces the capability-initializer binding across indices37..58.

The live byte value, any negotiated/runtime capability changes, and the implementation of unit15/function10 in the identified PMU image remain unproved. The packed setters belong to other HAL selections; forcing their flags onto TU102 would not prove firmware support. IDB comments and names were added for these stores and methods. No command was enqueued and no remote hardware state was changed.

### PMU request inventory and address-bearing read candidate (2026-10-09)

The real wrapper's235 xrefs resolved to180 distinct decompiled caller ranges. Literal-header inspection found candidate assignments in77 ranges; this is an inventory, not proof that every literal belongs to the actual request argument or every merged range is one function. The inventory is saved in IDB netnode `$ cmp50hx.pmu_request_candidates`, with no decompile errors. Known unit19 clients include dynamic P-state operations, showing that blindly trying unit/function pairs could mutate state; no request was sent.

Candidate `0x5205C9C` has a particularly relevant shape: it clears the caller's second output word, puts the first input word at request offset`0x14`, sends unit15/function10 with length24, and on success returns reply word`0x10` to the caller. It is an inferred PMU register-read helper, gated by PMU/controller readiness and byte`PMU+0x577`. This gate's initializer and live value remain unresolved. The neighboring register-classification code and input/output shape motivate the interpretation; no hardware result yet proves a missing-GPC read.

The exact GPU method-table trace must seed `OBJGPU+0x80` with the chip descriptor pointer, because initializer `0x5949618..0x594C264` reads its index there. TU10237 and GA10042 both bind slot`+0x240` to `0x5948C38`, a return86 unsupported stub. They do **not** bind the candidate helper. GH10058 binds a different method. Reproduction: `.analysis-tmp/130-gpu-pmu-read-hal.py`. This architecture check blocks treating the shared helper as a stock TU102 public control path; it does not by itself prove the PMU firmware's unit15/function10 is absent.

The public `NV2080_CTRL_CMD_GPU_EXEC_REG_OPS` definitions expose global/context/device operation types but no explicit PMU-routing type in the inspected SDK section. A decoded direct-byte-store search for offset`0x577` in PMU code and generated-initializer ranges found no setter; computed/indexed, bulk or packed writes remain possible. The next investigation is that capability/firmware support and an actual route to this request. No remote firmware, register, driver or boot state changed. Names, parameter roles, bindings and limitations were saved in the IDB.

### Canonical PMU sender and RPC header (2026-10-09)

The receive object's interface also resolves the actual send route: table `0x404E9D0`, slot `+0x30`, points to `0x59D64F0`. That thunk adjusts the interface pointer by -8 and invokes complete-object table `0x404E9B8`, slot `+0x68`, which selects `0x57B213C`. The previous send-side candidate `0x57C3BA0` is not the selected method for this interface; its apparent lack of direct refs should not have been treated as a reason to invent callers. Static verification: `.analysis-tmp/129-pmu-request-transport.py`.

`0x57B213C..0x57B2738` was recovered from a merged parent after checking its independent prologue, preceding stack-failure call, and absence of direct noncall cross-boundary branches. It finds a free slot in the same 64-slot/56-byte pool, writes the slot's sequence to request byte3, saves the first16 bytes plus caller buffer/length/callback, assigns a monotonically increasing request token, and calls queue writer `0x57AC448`. A synchronous path waits through `0x57B1ED0`; failed sends clear the tracked slot.

Recovered header fields are flags byte0, unit byte1, function byte2, sequence byte3, and reply-status byte5. The remaining header fields are unclassified. The sender rejects lengths <=15; the receiver bounds tracked buffers to16..2048. Per-unit synchronous/recovery bookkeeping touches a byte array beginning at complete-object `+0x17CC`; arbitrary unit IDs are not validated by this observation and must not be submitted speculatively.

Wrapper `0x57B541C..0x57B5980`, used by235 recorded xrefs, was likewise separated from several merged subsequent entries. It dispatches interface slot `+0x30`. One inspected caller at `0x57B7020` builds unit15/function8, length40, and consumes multiple returned fields; its operation remains unclassified, with no proven arbitrary register-address parameter. It is not yet a register-read probe. Function and parameter names were saved in the IDB; decompiler bad-SP/float artifacts remain and are not evidence of protocol field types.

The request/reply transport is now linked end to end, but the supported unit/function for a PMU-side missing-GPC read is still absent. The next action is to classify real wrapper callers and their field initialization against the identified PMU image. No request was enqueued or remote hardware state changed in this pass.

### PMU reply-interface binding and request tracking (2026-10-09)

`0x57A8928` is a queue-service scheduling wrapper. It either calls the receiver interface directly or checks ring emptiness with `0x57AC714`, sets pending byte `PMU+0x1810`, and queues worker `0x578B45C`. The ring predicate reads two register addresses supplied at parameter offsets `+0x14/+0x18`, validates their counters against 15, and compares equality. It is not an arbitrary register-read request command.

The deferred worker had a merged tail: independent function `0x578B5B4` followed it. The boundary was repaired to `0x578B45C..0x578B5B4` after checking direct branch crossings; its valid-path shrink-wrapped prologue at `0x578B4A0` remains part of the worker. It finds the GPU by ID, clears pending `PMU+0x1810`, and invokes the same receiver service.

PMU construction at `0x57A5620` saves its receiver interface to `PMU+0xFA0`. Constructor `0x59E61A8` allocates `0x17F0` bytes, sets interface/table pointers, and returns the interface at complete-object `+8` through member `+0x9A8`. That interface's table `0x404E9D0`, slot `+0x38`, holds thunk `0x59D651C`. The thunk adjusts the interface back by eight bytes and invokes complete-object table `0x404E9B8`, slot `+0x70`, which is `0x57C479C`. Reproduction: `.analysis-tmp/128-pmu-reply-transport.py`.

Receiver `0x57C479C..0x57C4DAC` was also merged into the preceding send-side routine. Its own prologue and absence of direct noncall cross-boundary branches justified recovery. It fetches queued reply records, differentiates asynchronous messages from tracked responses, checks response sequence <=63, and accesses a 64-slot pool with 56-byte stride. For tracked requests it validates expected buffer length against 16..2048, copies response data when appropriate, translates firmware status and invokes completion callbacks. Important slot fields are callback `+0x9D8+56*sequence`, buffer `+0x9F8+56*sequence`, and expected length `+0x9F0+56*sequence`. These are transport bookkeeping fields, not topology values.

This establishes a concrete PMU-to-GSP reply route and identifies the independent send-side candidate at `0x57C3BA0`. The exact outgoing payload ABI and a supported PMU register-read unit/function remain unproven. No command was enqueued, and no remote PMU, driver or GPU state was changed. Function boundaries, interface-adjustment relationships, parameter names and limitations were saved in the IDB.

### Falcon registration, PMU interrupt path, and dynamic code overlays (2026-10-09)

`0x518DA5C` is a generic Falcon initialization/registration routine: it allocates optional controller bookkeeping, initializes configuration fields, invokes engine-interface methods, and calls the exact public `gpuAddConstructedFalcon_IMPL` registry helper. It has many engine callers. Its body does not establish a PMU quiesce or original-firmware restoration operation; the indirect engine methods require separate tracing. The PMU initializer `0x57DE660` supplies its associated Falcon object to this routine.

Entry `0x57DE818..0x57DEB78` was recovered as another independent function after checking its entry/prologue and direct branch boundaries. Its role is interrupt service, not loader recovery: it obtains event bits, handles `0x20/0x40/0x10`, invokes queued-message/error paths, clears serviced status, and conditionally re-arms an interrupt. The generic status helper `0x517F844` ANDs register reads at relative offsets `8`, `0x18`, and `0x1C`. PMU per-chip table assignment places this handler at slot `+0x278`. The `0x40` path reaches `0x57A8928` or a message-service interface; that is a concrete next path for the resident command/reply ABI. Context construction and complete recovery are still not proved.

The larger PMU descriptor has a **v2-style** prefix compatible with an extra word before the boot fields; the rejected v1 offsets were shifted. Candidate fields now correspond to boot code offset0/size`0xFF`, IMEM offset/entry`0x5E00`, application offset`0x100`/size`0x8AF00`, resident code size`0x3ED0`, resident-data offset`0x52600`/size`0x2C6C`. `app_offset+app_size` exactly equals the 569344-byte reference image. These names remain inferred from prefix correspondence and bounds, not a complete recovered private ABI.

There are 130 `{start,size}` records beginning at descriptor offset `0x90`. They are nonempty, in bounds, and exactly contiguous from `0x3F00` to `0x52598`; the following word is zero. Their size equation `0x90+130*8+4=0x4A4` exactly matches the acquired 1188-byte descriptor. The second count-like word at `0x8C` is 50 and remains unclassified. This dynamic array must not be forced into the public fixed-64 layout or treated as 130+50 records. Reproduction: `.analysis-tmp/127-pmu-overlay-layout.py`.

The captured live physical page from BDF03 overlaps code record105 in an image-offset model, or records104/105 in an application-relative model. BDF04 overlaps record21 in either model. Runtime virtual tags and the coordinate model are not resolved. Thus flat file offsets are not executable PMU PCs. This narrows firmware navigation without demonstrating a register-read command or an SM unlock. IDB function/parameter names and evidence records were saved. No remote hardware state was changed in this pass.

### Common-loader staging ABI and descriptor separation (2026-10-09)

The larger 1188-byte PMU descriptor was compared with the public [Nouveau low-security descriptor layouts](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/nouveau/include/nvfw/ls.h). Its common header prefix includes `0x290`, `0x87100`, tool value 4 and a build/date record, but applying the legacy v1 offsets produces impossible overlay counts 11372/130. That layout is rejected; its field names must not be copied onto the new descriptor. `.analysis-tmp/125-pmu-image-layout.py` now reports this rejection rather than treating the guessed layout as valid.

Configuration `0x57A6400` first checks the larger chip-selected archive, then the observed present-image branch acquires the **common** loader pair from table `0x40238A8`. Its object fields `+0x1800/+0x1808` therefore refer to the common 24-byte loader descriptor and 768-byte image in that branch, not to the larger PMU application metadata/image. This distinction explains why the staging routine expects the six-word common descriptor. It does not imply that the current live PMU can be replaced without a handoff.

TU102 PMU slot `+0x2D0` selects `0x57E22AC`. That routine accepts an `RM_FLCN_BL_DMEM_DESC` input: its check of input dword8 matches `ctxDma` at offset `0x20`, and its transfer length is 84 bytes, matching the public structure in `rmflcnbl.h`. It writes the common loader's start tag shifted by eight to PMU BOOTVEC `0x10A104`, then calls a controller start method and an optional wait path. This establishes the loader-call ABI; it does not establish the complete running-firmware recovery path or the legality of an unsigned replacement image.

Common PMU binder `0x59DAC5C..0x59DADF8` invokes nested binders `0x59D514C` and `0x5B780A0`, then tails to the per-chip table installer. Its correct input roles are RM descriptor/index3 and GPU descriptor/index37. Using the standalone GPU-table calling convention for this common binder produced different callbacks and was rejected. The corrected static trace retains the previously proven storage getters and staging method. Reproduction: `.analysis-tmp/126-trace-pmu-common.py`. Several command-block callbacks used later by staging are still zero at this static initialization point; they are not usable live pointers and require their runtime construction path to be recovered.

Slot `+0x2C0=0x57CF8DC` is **not** a demonstrated reset method: it saves `R[0x10A040]` once into object `+0xF70` and sets a valid flag at `+0xF6C`. Slot `+0x2C8=0x57CF898` clears that flag and register bits `0x300`; it does not restore the previous PMU application. `0x57DF33C` waits through a command-block callback, processes output state and clears an execution flag; complete restoration remains unproven.

Initializer `0x57DE660..0x57DE818`, previously merged into `0x57DDA60`, was recovered after verifying its separate entry/prologue and absence of direct noncall cross-boundary branches. It prepares the associated application-controller state and calls `0x518DA5C`; that is the next construction path to trace. Names, parameter roles and common-loader relationships were saved in the IDB. No remote register write, firmware replacement, driver change or reboot was performed in this pass.

### TU102 PMU storage callbacks and live code-page match (2026-10-09)

A decoded-store scan identified candidate method-table initializers, followed by static execution of the exact GSP ELF for GPU NVOC37/RM3. Initializer `0x5B37CC8..0x5B39248` installs PMU storage callbacks `+0x300=0x5B0AAFC`, `+0x308=0x5B0AB1C`, `+0x310=0x5B0AB5C`, and predicate `+0x3C8=0x57CFDA4`. The three getters return archives at `0x4025340`, `0x4025318`, and `0x40252C8`, respectively. Reproduction: `.analysis-tmp/124-trace-pmu-tu102-storage.py`.

Each archive contains selectors18/35. All share a 1188-byte descriptor at storage `0x4BF4ED0` (868 compressed bytes at `0x4A1E278`), SHA256 `8aad170d71a78298c4bff01d746e8210f9adc8ada6d43f2170525f78aad3367a`. Each image is 569344 bytes. The default `+0x300` reference is at storage `0x4BF4EE8` (209709 compressed bytes at `0x49EAF48`), unpacked SHA256 `2d667ccb39f1068618bd60d68455ff3f5d5e32ae967383cb43a6886861fb79bf`. `+0x308/+0x310` refer to different raw images with SHA256 `8d5a94be6959d1d38d7fb088d1ee46d1397dc0da86ab9ecb1906c06f068d19e1` and `5604c4f8f5ce623d3b5b16d8d52f28412c880aa910cd9c66b9053f32f22006c7`. All compressed outputs were checked against their CRC32/size trailers. These are distinct from the 768-byte fallback loader pair.

The existing live IMEM samples from probe122 match full 256-byte pages in the larger default reference: BDF03 at image offset `0x47200`, BDF04 at `0x15700`. Both were read from physical code offset `0x5E00`; this is evidence of cached code content from the PMU firmware family, not evidence that that physical location still contains the original bootstrap routine. Raw page matches are absent from the alternate images. Their possible transformation before execution remains untraced, so this comparison does not by itself prove which runtime selector/variant was used or identify the complete live firmware by hash.

The predicate `0x57CFDA4` was merged into `0x57CFD34`; its independent prologue and lack of direct cross-boundary branches justified repairing the boundary. It reads OBJFUSE-relative `0x640` and returns bit0 clear; the established TU102 resolver would map that offset to BAR0 `0x21640`. Its exact fuse field name and the other selector feature gates remain unknown. Function names, parameter roles and table relationships were saved in the IDB.

A scan of the default reference found no direct four-byte literal for the tested GPC/TPC register addresses, and no useful PMU/register-command ASCII names. These limited searches do not prove absence of a command or a synthesized/indexed register address. The local public PMU SDK headers did not expose a general PMU register-read command. The next work is the resident firmware's dispatcher/loader-staging ABI, with code-cache addressing accounted for; replacing the live PMU with the unrelated fallback image is not justified. No remote hardware state was changed in this pass.

### PMU configuration boundary and fallback Falcon loader (2026-10-09)

The former `RmPmuInitializeConfiguration` range `0x57A5E3C..0x57A6BF0` merged two independent functions. `0x57A6400` has its own stack prologue and no direct branches crossing the split. The preceding entry's null-input assertion path faults on a load from address `0x18`, followed by EBREAK; its apparent fallthrough is not a valid-input startup path. The configuration name and bootstrap-mode comments were moved to `0x57A6400`; `0x57A5E3C` is now `pmuSetupCapabilityState_inferred`. Bootstrap mode `+0xDCC`, registry queries, and PMU blob acquisition belong to the second method. Remaining bad-SP/indirect-call decompiler artifacts require instruction checks.

Configuration acquires selectors 18 and 35 from the two-entry table at `0x40238A8`. Selector18 storage `0x4BF4F90` refers to 24 bytes at `0x406DE60`; selector35 storage `0x4BF4FA8` refers to 303 stored bytes at `0x478F3F8`, expanding to 768 bytes. The latter is raw DEFLATE with an eight-byte CRC32/size trailer; both trailer fields and output size were checked. Reproduction script: `.analysis-tmp/123-pmu-config-blobs.py`, which verifies the exact ELF hash before reading PT_LOAD bytes.

These blobs match the public `RM_FLCN_BL_DESC` and image layout in `src/nvidia/arch/nvalloc/common/inc/rmflcnbl.h`: start tag `0x100`, DMEM descriptor load offset 0, code offset 0/size `0x200`, and data offset `0x200`/size `0x100`. The first 512 image bytes decode as Falcon loader code: it sets external DMA bases, performs XCLD/XDLD transfers, waits, and calls the target entry. The DMEM field accesses match `RM_FLCN_BL_DMEM_DESC`: context DMA `+0x20`, code base `+0x24/+0x28`, nonsecure/secure offsets and sizes, target entry `+0x3C`, data base/size, and arguments `+0x4C/+0x50`. Descriptor SHA256 is `dbae064d7b4d30f8575eb51a00ad577776306c3cfb0170a6634febf6a547b7bc`; unpacked image SHA256 is `18328b687f89e21857dddffc7ed8d41b6554367b95660af0b158e9dd3bba8293`. This is a loader handoff, not an SM-mask write or a demonstrated PMU read command.

`0x5799E74`, named `pmuSelectFirmwareStorageByState_inferred`, selects object callbacks at `+0x300`, or `+0x308/+0x310` after feature checks and a predicate at `+0x3C8`. The live TU102 bindings and use of the fallback pair remain unproven. The next concrete task is to recover those callback bindings and the caller that stages this descriptor, then identify where the PMU can be quiesced and returned to its original image. No remote PMU reset, firmware change, driver replacement, or reboot was performed in this pass. The separate host-read snapshots do not establish that this loader is currently resident.

### Live PMU state and non-destructive PIO reads (2026-10-09)

On stock boot `821390d4-5b5f-4888-ac1e-af6205853df1`, both PMUs have entry register `0x5E00`, CAPS `0x400E0100`, and CAPS2 `0xEA104136`. Control reads vary between `0x40` and `0x60`; the documented STOPPED bit is clear in every sample, while SLEEPING changes. The PMU cannot be assumed halted merely because CUDA is idle. The old reset-enable candidate `0x22210` returns `0xBADF1100` and must not be used as a TU102 reset recipe. Host handshake reads remain `0x50001` on active GPCs and BADF on the missing GPC. Snapshot: `.analysis-tmp/120-pmu-state.json` and reader `120-read-pmu-state.py`.

Register interpretation follows the [Envytools Falcon map](https://github.com/envytools/envytools/blob/master/rnndb/falcon.xml). The [older Nouveau PMU code](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/nouveau/nvkm/subdev/pmu/gt215.c) is comparative load/start information; it is not a TU102 reset specification. NVIDIA's matching public `kernel_crashcat_engine_tu102.c` uses indexed DMEM read ports and AINCR, supporting the readback convention without requiring PMU replacement.

Probe 121 read 2 KiB of resident DMEM through port 3 and the standard port 0, changing only the selected read-index control and restoring it in `finally`. Initial mmap byte-slice reads unexpectedly advanced the index by `0x1000` rather than `0x800`; those snapshots are not valid contiguous DMEM images. Typed `ctypes.c_uint32` accesses then advanced by exactly `0x800`, and port0/port3 results matched on each card. Each original index was restored exactly. Correct snapshots: `121-pmu-dmem32-port0.json` and `121-pmu-dmem32-port3.json`; both ports give BDF03 SHA256 `26a66229012d054c7d5d80b7ecc794900aa14943873bbbfc01caeb2949a5e88a` and BDF04 SHA256 `c6746cdf4c74f99166f37b5ddef747fd0dd85140a78419f155ec8169216a874e`. Neither snapshot matches the initial PreOS/type8 DMEM image; live mutation and different resident applications are not distinguished by this comparison alone.

Probe 122 read one 256-byte physical IMEM page at offset `0x5E00`, with exact index advance and restoration on both cards. This offset equals BOOTVEC, but virtual-to-physical code translation is not established; the returned bytes must not be described as the executing entry routine without that mapping. Both pages are nonzero and differ across cards. Snapshot: `122-pmu-entry.json`; reader `122-read-pmu-entry.py`. No code or data upload, PMU reset, firmware replacement, driver change, or reboot occurred in these port-read probes.

Post-probe topology and CUDA census (`122-post-pmu-read-topology.json`, `122-post-pmu-read-census.json`) confirm the same stock boot, stock PLM/all-zero A40, ring count 5, and 56 dispatched SM per card in all three passes. No current-boot Xid/RM initialization error was found. This validates PIO readback and index restoration, not PMU execution of the missing-GPC register read. That latter experiment still requires proving a PMU quiesce/entry/restore boundary or a supported command in its resident application. Do not replace a live PMU with the clear type8 image based solely on these snapshots.

### Clear PMU condition and startup-call path (2026-10-09)

The exact clear type-8 PMU image (SHA256 `c3352b8c10bfbfebff81c3e0736641e4f835145c0f1511d9a988bb44b1e508ee`) contains a 45-entry opcode table. The interpreter at Falcon PC `0x12FB` scans opcode/operand-format pairs at DMEM `0x9B`, reads operand formats relative to `0x17C`, and selects handler PCs from the separate array at `0x1D0`. The format offset is not a handler index. Reproduction: `.analysis-tmp/119-pmu-condition-path.py`.

The condition path is now instruction-verified: opcode `0x75` enters `0x1239`, obtains the condition-table index, and calls `0x11D6`. That function loads a 12-byte `{register,mask,expected}` record and calls `0x1039` with those fields in `r10/r11/r12`. `0x1039` reads `D[0x14000000 | register]`, masks it, compares the expected value, and returns the comparison flag. A false condition clears init-context byte `+6`; a true condition leaves the previous execution state unchanged. `NOT` (`0x38`, handler `0xE21`) toggles that byte; `RESUME` (`0x72`, handler `0xF4D`) sets it to one.

`CALL` (`0x5B`, handler `0x14BB`) checks the same byte and skips the entire child interpreter invocation when zero. `NV_REG` (`0x6E`, handler `0xF23`) likewise checks it, then performs mapped read/AND/OR/store through `D[0x14000000 | register]`. Thus the six conditions on raw GPC-disable register `0x21C1C` genuinely suppress the complete guarded startup callbacks, rather than only a count query. Existing callbacks `0x897F/0x89AB/0x89D7/0x8A03/0x8A2F/0x8A5B` and their per-GPC mask/zero comparisons remain unchanged in the corrected ROM decode. This is static clear-interpreter evidence; pre-driver loader staging and actual callback execution remain unmeasured.

The script report parser was corrected to discard lines containing only wrapped hex bytes. Its former regex could retain a final byte such as `06` or `14` as a fake command. Those were output-wrapping artifacts, not evidence of unsupported init opcodes. Corrected report109 still finds 73 CMP scripts and the same six guarded callbacks; two RTX control ROMs report 81 and 75 scripts. Docker/Envytools were restarted for the local analysis; no remote register write, module replacement, or reboot was made in this pass.

The next distinct probe is a read of the missing GPC handshake through the PMU mapped aperture, compared with the host BAR0 result. It requires proving how to enter and restore PMU state first. A host `BADF` reply must not be used as the initial value of the callback's masked write. Forcing the GPC condition true is a hypothesis for callback replay, not a demonstrated SM unlock; the independent raw-mask, routing, and silicon-capacity questions remain open. External Falcon function names, argument roles, and context fields were saved as IDB netnode metadata rather than assigned to unrelated GSP addresses.

### Early boot order and stale-object logging build (2026-10-09)

Branch tracing of the authoritative stockflow host source resolves normal startup as: initial FwSec/FRTS (third textual call site), `g_cmp50V274FwsecReady=true`, backward jump to `cmp50_v274_commit`, signed SEC2 pass, sanitize, FwSec replay (second call site), then stock Booter. The first textual FwSec call belongs to a persistent-ready retry. Textual order alone is misleading here. Production FwSec is BIT-p application `0x85`, target ID 7, and the public `kgspExecuteFwsec_TU102` passes the GSP KernelFalcon to HS execution; this is distinct from the PMU-targeted type-8/82/83 images.

Probe 118 added only read/log calls to the host bootstrap, but its first incremental binary reused stale objects from the copied build tree. Boot `ac6138c5-34b7-4728-a7ff-acdf0b1e84db` exposed the contradiction: BDF03 PLM changed to `0xFF` and candidate gate `0x21040` to 1 despite no such writes in the new source. Binary strings contained `CMP50_SEC2_OVERRIDE_GATE_V1` and `CMP50_FUSE_RECONFIG_PLM_PAYLOAD_V1`; the corresponding source contained neither. Therefore post-SEC2 snapshots from this candidate are not clean read-only evidence. This is a build contamination finding, not a newly demonstrated topology mechanism.

The original modules were immediately restored by exact SHA256 and rebooted. Recovery boot `181b068b-a05c-4a8e-a716-571220e892e0` confirmed stock PLM, all A40 words zero, and ring count 5 on both cards. A clean rebuild completed in the isolated probe source, with a separate deployment backup and explicit rejection of stale gate/A40 payload markers. Artifacts: `.analysis-tmp/118-early-topology/`. A source diff alone does not establish the behavior of an incrementally rebuilt module copied from a used experiment tree. A limited follow-up binary-marker audit found neither `CMP50_SEC2_OVERRIDE_GATE_V1` nor `CMP50_SEC2_CTRL_OPT_GPC_PAYLOAD` in probes 112/113/114/116/117; it is not an audit of every possible stale object.

The clean candidate core SHA256 was `b9ce628dcc0345a63f77ad154c974d69b9082de65cf65747ec5fa7282f20f9fe`; UVM SHA256 was `78bb979976e7268302874cfe46f781777cf7ff593af09058a8c7c48944e85ac5`. Boot `b6311643-62f0-4ea5-b398-a4eeaf35b5e5` showed stock PLM, zero gate, zero A40/shadow words, and the already disabled raw masks at the **first bootstrap-entry snapshot**. Both cards already had ring count 5: BDF03 GPC disable `0x10` and TPC masks `[1,2,0,0,0x3F,0]`; BDF04 GPC disable 1 and TPC masks `[0x3F,1,1,0,0,0]`. These readings stayed unchanged before/after the initial FwSec, after-SEC2 FwSec replay, and persistent-ready retry FwSec. Both cards dispatched 56 SM in each of three census passes. No Xid or RM initialization error was found. Exact stock module files were restored and a final recovery reboot started.

Final recovery boot `821390d4-5b5f-4888-ac1e-af6205853df1` verified original module hashes, stock PLM and all-zero A40 on both cards, ring count 5, and three dispatch passes of 56 SM per card. Candidate and restored SM-ID sets were identical. No current-boot Xid or RM initialization error was found; WoL remained `g`.

This clean measurement places the observed restricted topology **before driver GSP bootstrap and its first FwSec/FRTS execution**, not merely after the tested A40 insertion point. It does not identify the original producer or prove an earlier latch can be overridden. The next useful scope is the pre-driver VBIOS/PMU initialization and its block reset/handshake path; moving the same write across the driver FwSec replay alone does not address the earlier topology state.

### SEC2 all-slot write followed by stock ring startup (2026-10-09)

Probe 117 combined the exact measured SEC2 payload from probe 116 with the previously tested stock ring enumeration/start sequence from probe 113. Only BDF03 was affected. Ring replay required stock PLM, six A40 words of `0xFF`, a five-GPC ring, idle ring command, and `0x122204=2`. Two waits were limited to 100 polls of 20 ms; enumeration timeout releases `0x122204` before returning. No host A40 write was added; the seven added host writes target only the known ring controls.

Candidate boot `710d88e3-806c-4c18-9e33-ab3e738f3455` logged successful ring completion: before=5, after=5, command=0, result=1, GPC-disable status=`0x10`. All six A40 values persisted as `0xFF`, while raw TPC disables remained `[1,2,0,0,0x3F,0]` and PLM remained stock. BDF04 stayed stock. Both cards reported and dispatched 56 SM in each of three 4096-block census launches. No Xid or RM initialization error was found.

Candidate core-module SHA256: `ecc25678407f88791fc7d7d3653353262908b01d211740f2f26b96fc3f71be09`. Artifacts: `.analysis-tmp/117-sec2-all-a40-ring/`; remote `/home/xrip/tmp/cmp50-sec2-all-a40-ring-20261009/`. Initial preparation stopped on an incorrect audit expectation of eight host writes; the actual sequence has seven. This assertion was corrected before building or installing modules; the prepared source was inspected and the SEC2 source checked byte-identical to probe 116. Stock module files were restored by exact hashes and a recovery reboot started.

Recovery boot `f3621dde-5bd9-432a-8728-894ff7e2957c` verified original core/UVM hashes, all A40 slots zero, stock PLM, ring count 5, and three dispatch passes of 56 SM on each card. The candidate and restored SM-ID sets were identical. No current-boot Xid or RM initialization error was found; WoL remained `g` on `enp6s0`.

The combination of a successful privileged all-slot A40 write and completed stock ring replay is insufficient for activation at the tested initialization point. Neither the fuse-control latch nor earlier boot state is proven by this negative result. The result does not establish that physical dormant SMs are recoverable or unrecoverable.

### All-six-GPC privileged A40 chain (2026-10-09)

Probe 116 extended the acknowledged SEC2 sequence to eight records: open RECONFIG_PLM to `0xFFFFFFFF`, write `0xFF` to all six physical TU102 A40 slots (`0x21A40..0x21A54`), then restore RECONFIG_PLM to `0xFFFFFF8F`. BDF03 was the target and BDF04 the control. The mutation requires stock PLM and six zero A40 words; it adds no host GPU register write. Each record uses the proven `0x30`-byte layout. The original 26-dword cleanup tail was copied to `0xBE88`, ending at `0xBEF0`, with an explicit allocation-size guard. The executed payload logged a 64000-byte buffer, larger than the required 48880 bytes.

Candidate boot `0585dca7-62be-4a75-bd61-2654f74afad8` confirmed all six A40 words read `0xFF` after GSP startup, with PLM restored. The target raw TPC mask remained `[1,2,0,0,0x3F,0]`, GPC-disable status remained `0x10`, and ring GPC count remained 5. BDF04 stayed stock. Both cards reported 56 SM and dispatched 56 distinct SM IDs in each of three 4096-block launches (12288 observations per card). No Xid or RM initialization error was found. GPU ordinal order changed on this boot; all mutation/comparison scope used PCI BDF.

Candidate `nvidia.ko` SHA256: `155980b543f20f14a19f8d48bf6933809e58a0d9649f090473c6a85549c26fa9`. Artifacts: `.analysis-tmp/116-sec2-all-a40/`; remote `/home/xrip/tmp/cmp50-sec2-all-a40-20261009/`. The exact stock module files were restored. Recovery boot `22fda35a-e262-4e67-9158-927447873c9e` confirmed the original core/UVM hashes, stock PLM, all A40 slots zero, ring count 5, and three dispatch passes of 56 SM on each card. Candidate and restored SM-ID sets were identical. No current-boot Xid or RM initialization error was found, and WoL remained `g` on `enp6s0`.

The tested all-slot SEC2 chain is insufficient to change the active topology. This closes the all-slots issuer difference left by probes 113/114, but does not establish a latch contract, test an earlier initialization stage, or prove dormant silicon capacity. A SEC2 all-slot write combined with a subsequent ring replay has not yet been tested; the earlier ring-replay probe used host A40 writes and left full PLM open.

### A40-related GSP getter architecture audit (2026-10-09)

A decoded-operand scan of GSP ranges `0x5170000..0x51A0000` and `0x52A0000..0x5319000` covered 158046 code heads. The MCP `find` immediate search is unreliable for this RISC-V IDB: it returned no match for `0x100`, despite the known `li a1,0x100` at `0x5058240`. Zero results from that tool cannot establish absence.

The scan found `0x518434C`, which returns `descriptorBase+4*(index+0x290)`, and `0x518455C`, which partitions the index before returning the analogous address. Static execution of the exact ELF's OBJFUSE initializer (`0x5B99514..0x5B9AF44`) binds the first to HAL slot `+0x2B0` only for GH100/NVOC58; the second is selected for GB100/GB102/GB110/GB112/GR100/GR102 (59/60/63/64/76/77). TU10237 and GA10042 instead select zero stub `0x5922868`. Their companion slot `+0x2A8` also selects a stub, and `+0x288` selects an unsupported/assertion stub. These later-architecture methods must not be presented as TU102 reconfiguration readers merely because their arithmetic includes A40. Descriptor bases and field meanings remain unresolved.

Another GA100 method, `0x5176740`, passes relative `0x1030` to resolver slot `+0x160`, reads bit zero at the resolved address (`0x821030` for GA100), and returns it. TU102's corresponding slot `+0x170` is constant-true stub `0x59224D4`. This is not evidence that TU102 needs a write to `0x21040`; the field's role is still unknown. Searches for indirect slot displacements also produce unrelated object data accesses (for example `0x518BF34` reads a descriptor pointer at `+0x2B0`), so the object type must be established at each candidate caller.

Reproduction script `.analysis-tmp/115-trace-fuse-a40-hal.py` verifies the ELF SHA256 and prints method assignments for the matching source NVOC selectors. IDB names/comments and netnode `$ cmp50hx.a40_hal_selection` were saved. This audit establishes architecture selection, not a live-object state or a hardware latch contract. No remote GPU write, module change, or reboot was made in this pass.

The next controlled hardware distinction is all six A40 words written by SEC2 in one chain: probe 114 covered only the first slot; probe 113 covered all slots through host writes. Before running it, the larger payload and relocated cleanup tail need bounds and instruction-flow checks. No newly guessed fuse-controller command is justified by this audit.

### Direct privileged A40 writer probe (2026-10-09)

Probe 114 tested the issuer distinction left open by probes 112/113. The existing acknowledged SEC2 chain was adapted in an isolated source copy: full RECONFIG_PLM `0xFFFFFFFF`, direct SEC2 write of `0xFF` to `0x21A40` on BDF03, then a SEC2 write restoring RECONFIG_PLM to `0xFFFFFF8F`. The original cleanup tail was retained at `0xBD98`; no host GPU register write was added. BDF04 remained the control. Only the two core/UVM modules were built and installed with exact stock backups.

Candidate boot `847701aa-5250-4c1c-be0f-717895037c97` confirmed A40[0] changed from zero to `0xFF` immediately after the signed pass, while PLM had returned to `0xFFFFFF8F`. A40 remained `0xFF` through sanitize, the final stock Booter, and GSP-ready. Raw TPC disables remained `[1,2,0,0,0x3F,0]`; GPC-disable status stayed `0x10` and ring count stayed 5. Both cards reported 56 SM and dispatched 56 distinct SM IDs in every one of three 4096-block launches (12288 block observations per card). No Xid or RM initialization error was found in the candidate boot log.

Candidate `nvidia.ko` SHA256: `5922c324c4b3323d5634b483c691af8813c52b0732439500453017f0b9f2fc78`. Artifacts: `.analysis-tmp/114-sec2-a40/`; remote `/home/xrip/tmp/cmp50-sec2-a40-20261009/`. An inherited payload diagnostic says `cleanup_shift=60`, but the patch itself moves the tail by `0x90` to `0xBD98`; the diagnostic text is not the layout evidence.

This establishes that the tested single A40 write succeeds through SEC2 without activating the missing TPC. It does not test every A40 slot through SEC2, a different latch sequence, or writes at an earlier initialization stage. Physical capacity remains unproven. Stock module files were restored with exact SHA256 verification. Recovery boot `65d6cbfc-0b33-4eac-86fa-bf21aec10287` confirmed stock PLM, all A40 slots zero, unchanged raw masks, and three dispatch census passes of 56 SM on each card. Candidate and restored-stock SM-ID sets were identical. No current-boot Xid/RM initialization error was found, and `enp6s0` retained WoL `g`.

### Common resource-mask helper boundary audit (2026-10-09)

After reconnecting IDA MCP, the GSP input and database were verified. The command handler at `0x52DE954` already has an independent stack prologue and function boundary; its prior cache interpretation is not explained by a merged entry there.

The common HAL `+0x200` tail wrapper at `0x530663C` reaches `0x5058090`, previously merged into `0x5057AC8`. Two independent entries were recovered: `0x5058090..0x50582F0` and `0x50582F0..0x5058638`. Each begins with its own stack prologue after a stack-check failure call, with no direct code references crossing the repaired boundaries.

`0x5058090` is now named `graphicsResourceGetIndexedMask_inferred`. It checks resource/feature gates, selects an active resource record by ID (stride `0xE90`), tests a member bit, obtains bits per member through manager slot `+0x758`, and extracts that member's range from a 256-bit resource mask. Assembly at `0x5058220..0x505827C` proves the extraction bounds and low-32-bit output. Its callee `0x58AC8C0`, named `bitMaskExtractRange64_inferred`, is a generic packed-bitfield extractor, not a hardware register reader. No direct GPU register write is present in the recovered helper. Exact resource field roles remain inferred. Hex-Rays float typing of the indirect call and local-allocation warnings must not be interpreted as hardware types.

Function and parameter names, comments, repaired boundaries, and hardware probe records (`$ cmp50hx.fullmask_a40_probes`) were saved in the GSP IDB. This helper gives no demonstrated new SM activation mechanism.

### Full privilege mask and six-GPC reconfiguration probes (2026-10-09)

The pinned upstream GA100 patch uses `RECONFIG_PLM=0xFFFFFFFF`, whereas our earlier TU102 probes used `0xFF`. Its final stock Booter pass was already present in the local path. Two isolated builds tested the remaining privilege-mask difference on BDF `0000:03:00.0`; BDF `0000:04:00.0` was the control. Only `nvidia` and `nvidia-uvm` were built, since the full build hits unrelated DRM API changes on kernel `7.2.9-cmp50hx`.

Probe 112 opened `0x210D8` to `0xFFFFFFFF` through the signed Booter writer, then wrote host register `0x21A40=0xFF`. Both values persisted through the final stock Booter pass and GSP startup. The raw TPC disable mask remained `[1,2,0,0,0x3F,0]`, and both cards still reported 56 SM. Boot ID: `ac5a3466-685b-4865-9b3d-9c5d4a874232`. Artifacts: `.analysis-tmp/112-fullmask-plm-a40/`.

Probe 113 used the same full privilege mask, wrote all six TU102 A40 slots to `0xFF`, and replayed the bounded stock VBIOS ring enumeration/start sequence. All six writes read back correctly. Ring enumeration completed with command zero and result one, but the GPC count stayed 5 and the raw TPC masks were unchanged. Both cards still reported 56 SM. Boot ID: `b8753e06-f392-4007-bb0a-33072e219dd2`. GPU ordinal labels changed on that boot, so comparison and mutation guards used PCI BDF. Artifacts: `.analysis-tmp/113-fullmask-allgpc-ring/`.

A CUDA PTX dispatch census sampled `%smid` over three launches of 4096 blocks per card. Each launch observed 56 distinct IDs on both candidate and restored-stock boots; the observed ID sets were identical. This is execution evidence beyond a reported count, but does not prove the total physical silicon capacity. No Xid or RM initialization errors were found in either candidate boot.

The original modules were restored and their exact hashes verified: `nvidia.ko` SHA256 `4ab5759bc3c314b92ab39267f77e837a6af81cd2fc3e3ea9ce73f7b98ad0d937`; `nvidia-uvm.ko` SHA256 `0c23d098ff50e737b9d10e5a7af30a9cefc7d505c1fd41c08909ded8cf2924e9`. Final stock boot `1f9f94e1-20da-472c-ac07-3000761a75e3` restored PLM `0xFFFFFF8F` and all A40 slots to zero, with 56 dispatched SM per card, no current-boot Xid/RM initialization errors, and WoL `g` on `enp6s0`. The TU102-relative OPT_PLM candidate at `0x210FC` already reads `0xFFFFFFFF` on both stock cards; its exact role remains inferred.

These results rule out the tested full RECONFIG_PLM mask and stock ring replay as sufficient changes. They do not establish A40 latch semantics or prove that a host A40 write is equivalent to a privileged SEC2 write. No direct SEC2 A40 write has yet been confirmed in this research.

### Shadow-control sequence and current read-only values (2026-10-09)

The main script clears the shadow banks under condition `0x2B`, `R[0x118C50] & 0x08000000 == 0x08000000`, then copies `R[0x21814]` to `R[0x21818]` and clears `R[0x1404]` bit 7. After RESUME it sets `R[0x1410]` bits 12..15 to 2 and clears bit 11; under the same condition it sets bit 11 again, before the ring fallback. The earlier script writes `0x21040=0` only when its bit 0 already equals zero (condition `0x52`). No decoded stock command sets these fields to a demonstrated TPC-enable mode or writes an enable mask to `0x21A40`.

Both live cards currently read `R[0x1404]=0x80`, `R[0x1410]=0x2000`, and `R[0x21040]`, `R[0x21810]`, `R[0x21814]`, `R[0x21818]`, `R[0x2181C]` all zero. `R[0xA00]=0x162A1000` and `R[0x118C50]=0`; `R[0x625488]=0xBADF1301` is invalid and must not be used to evaluate the condition at that address. These are post-initialization reads; they do not prove which conditions held during PMU boot. Exact TU102 field names, latch semantics, and any enable gate remain unconfirmed. Snapshot: `.analysis-tmp/111-shadow-control-readonly-result.json`, gathered with the read-only probe in `108-read-gpc-startup-state.py`. No GPU register write, driver replacement, or reboot was performed in this pass.

### SEC2 gated TPC-mask attempt and vendor-driver handoff (2026-10-10)

Probe160 tried `0x21C38=0` on BDF03 while SEC2 RESET_PLM was open, but omitted the separate PGRAPH reconfiguration gate. It read back `1`, so that run did not test the gated path. Probe161 reused the three-write SEC2 sequence from the PTHERM test: `0x210D8=0xFF`, target write `0x21C38=0`, then `0x21040=1`, all before the stock owner release; it relocated and retained the native reader and cleanup tail. The precondition was met (`0x210D8=0xFFFFFF8F`, raw GPC0 mask `1`), but the post-write native read and host BAR0 read both still returned `1`. The strict guard refused BDF03 GSP startup. This shows the mask was not cleared at the post-write read point; it does not distinguish a write rejection from a later restore before readback.

The host was returned to vendor NVIDIA 610.43.03 modules with exact SHA256 hashes: `nvidia.ko` `4ab5759bc3c314b92ab39267f77e837a6af81cd2fc3e3ea9ce73f7b98ad0d937`, UVM `0c23d098ff50e737b9d10e5a7af30a9cefc7d505c1fd41c08909ded8cf2924e9`. Final boot `050f9999-ab80-4a7f-9769-ef15495cd67c` has both GPUs idle, no current-boot Xid or RM-init errors, WoL `g`, and the baseline register state: GPC count 5, ring count 5, masks unchanged from baseline. A CUDA `%smid` census saw IDs 0..55 on each card across all three passes. Artifacts and exact research-module backups remain under `/home/xrip/tmp/cmp50-sec2-fuse-window-tpc-mask-20261010/deploy`.

## EFI signing and Secure Boot

The unlock EFI is launched directly by firmware, so Secure Boot checks its signer against UEFI `db`; MOK alone does not authorize this boot entry. A signature table confirms that an image is signed, but only firmware can confirm that the signer is trusted. Signing the EFI does not sign the patched Linux kernel modules, which need their own trusted signature.

Evidence: [Cyridd/cmpunlocker Secure Boot guide](https://github.com/Cyridd/cmpunlocker/blob/main/windows/README.md#secure-boot) and this project's direct `efibootmgr` EFI entry.

## Display output (TU102 CMP 50HX) — software path proven headless

The CMP 50HX's PDISP block is fuse-disabled, not absent. The 6-gate Booter-ROP payload variant (`efi-unlock/build.sh --display-write`) opens FLOORSWEEP_PLM and PMGR gates. The EFI clears the display fuse shadows (`STATUS_OPT_DISPLAY` 0x21C04 -> 0), pulses `PMC_ENABLE.PDISP`, and replays the donor DispPLL/UPHY init. PDISP revives as `NVC570_DISPLAY` with 4 HEAD, 4 SOR, and 8 WINDOW. The Windows driver starts with a registry software-VBIOS override, and compute is unaffected. The override uses a donor PG150 DCB for one DP connector. It repoints BIT 'd' DP scripts and leaves the BIT 'U' TMDS pointer NULL because repointing it caused a POST_START failure.

The test matrix, known-good configuration, PG150-C03 IFPD schematic inventory, board population list, and generator are in `docs/research/CMP50_DISPLAY_UNLOCK.md`, `docs/research/CMP50_BOARD_POPULATION.md`, and `efi-unlock-windows/display50/`. The board needs J1 and its support parts before a monitor test. Traces are present, but the parts are not populated.

## Linux PCIe Gen3 test on llm (2026-12-29)

The host ran kernel `7.2.9-cmp50hx` and driver `610.43.03`. It has 20 GiB CMP 50HX cards at BDFs `0000:03:00.0` and `0000:04:00.0`, plus a 10 GiB card at `0000:06:00.0`.

The NVIDIA `610.43.03` `nvidia-drm` module does not compile against this kernel's DRM atomic API. The build passed when `NV_EXCLUDE_KERNEL_MODULES=nvidia-drm` selected the four supported modules. `build.sh` now applies that exclusion for this exact kernel release.

With `cmp50_pcie_gen3=1`, the patched module reported Gen3 policy and adoption pass on all three cards. The active links remained at 2.5 GT/s. The kernel retrain logs reported Gen3 failures and Gen2 fallback. The boot service did not reach Gen2 during its first two minutes of retries.

For the Gen2 control, the module parameter was set to `cmp50_pcie_gen3=0` and the service target was set to `CMP50_PCIE_GEN=2`. After reboot, all three links reached 5.0 GT/s. The link widths were x16, x16, and x1. The boot service reported PASS and completed.

The NVIDIA RM probe passed for all three cards. All nine v1 and eight v2 issue-rate values were zero. RM reported 3584 GPU cores, 56 RT cores, and 448 tensor cores on each card. There were no Xid or RM initialization errors. The fork's `verify.py` rejected each report because it expects `CMP_SKU=1`; the RM query returned `CMP_SKU=0` on all three cards. Its other checks passed.

Cyridd's `cmp40_pcie_speed` helper was compiled from its source and tested on BDF `0000:03:00.0` with `NVreg_EnablePCIeGen3=1` and `RMPcieLinkSpeed=0x5`. `NV2080_CTRL_CMD_BUS_SET_PCIE_SPEED` with speed 2 returned success. The same command with speed 3 returned `NV_ERR_NOT_SUPPORTED` (`0x56`) after 15 retries. The link remained at Gen2 x16. The reported Linux Gen3 result in the Cyridd project uses a CMP 40HX with the proprietary `620.70.06` driver; it does not cover this CMP 50HX on `610.43.03`.

The build logs, module and initramfs backups, boot logs, service logs, PCIe snapshots, and RM probe outputs are under `/home/xrip/tmp/cmp50-nvlight-linux-build-20261229/`.

## EFI and NVIDIA 620.70.06 test on llm (2026-12-29)

The host is UEFI booted with an ESP mounted at `/boot/efi` and Secure Boot disabled. The CMP50 EFI application built successfully with SHA-256 `7717f1d1e20e854184d71524182a1cf204f081c9b9c7fd00d3e2015d57ece0ec`. It ran from BootCurrent `0004`, reported `FUSE_PASS` with `FUSE_WDATA=0`, and completed the compute unlock. It does not flash motherboard firmware. The installer adds an EFI boot entry and puts it first in BootOrder. The first run selected the existing Ubuntu entry for BootNext. `install-linux.sh` now finds the new entry by label, and a repeat run correctly selected BootNext `0004`.

The EFI application processed only BDF `0000:03:00.0`. This card is a 20 GiB model, but its WPR latch read `0x1ffffe00`, so the first EFI run selected 10 GiB geometry. The `fb=20g` override corrected this on a later 610.43.03 boot. The 620.70.06 test used the earlier 10 GiB EFI setting, so it does not validate full VRAM capacity on that card.

With NVIDIA `620.70.06` stock open modules, BDF `0000:03:00.0` returned full-speed issue-rate values and 3584 GPU cores. BDFs `0000:04:00.0` and `0000:06:00.0` returned restricted issue-rate values. The existing EFI application therefore does not unlock all three cards in this host during one boot.

The 620.70.06 modules and userland loaded all three cards. They reported `Device Max=1`, and `NV2080_CTRL_CMD_BUS_SET_PCIE_SPEED` at speed 3 returned `NV_ERR_NOT_SUPPORTED` (`0x56`) with `NVreg_EnablePCIeGen3=1` and `RMPcieLinkSpeed=0x5`. The one-card Gen3 policy helper raised BDF `0000:03:00.0`'s LnkCap to 8 GT/s, but the link stayed at 5 GT/s and the RM command still returned `0x56`.

The host was restored to the backed-up `610.43.03` userland and modules. All three cards are visible, full-speed compute probe results remain available from the earlier run, and the links are stable at Gen2 x16, x16, and x1. The EFI entry remains first in BootOrder. The 620.70.06 package, module artifacts, rollback script, and runtime logs are under `/home/xrip/tmp/cmp50-driver-620.70.06/` and `/home/xrip/tmp/cmp50-efi-test/`.

An in-progress port of the stockflow, PCIe, ReBAR, RT-count, P2P, and high-address patches compiled as a 620.70.06 open-module test against `7.2.9-cmp50hx` when `nvidia-drm` was excluded. The profiling patch was omitted, and some P2P and ReBAR hunks did not apply. The patched 620 module then failed during GSP initialization on all three cards. The kernel log reported signed Booter error `0x1c` and `RmInitAdapter failed! (0x62:0xffff:2205)`. The 610.43.03 modules and userland were restored after this test. The 620 patch adaptation remains a scratch experiment under `/home/xrip/tmp/cmp50-driver-620.70.06/`.

The 610 IDB at `decompil/gsp_tu10x_610.43.03.elf.i64` covers GSP-RM, not the SEC2 Falcon Booter. NVIDIA 620.70.06 embeds a different TU102 Booter image. The 610 production image is 59136 bytes with SHA-256 `e0f0fc93da097b5b68e5af3adb58b2235ed1fad5fce0b23592d3895af44cb743`. The 620 production image is 59648 bytes with SHA-256 `38fc45e436d1de8ad2f251ed7ec6f3baffcedba219cf86964ccccd8d9a902bf9`.

I extracted and disassembled the 620 debug Booter with `envydis`. Its candidate gadget locations differ from the 610 debug image. A scratch remap built, but it still produced signed Booter error `0x1c` against the production driver. Replacing the 620 Booter with the 610 image passed the Booter call but left WPR2 down while the 620 V1 metadata handoff was active. The 620 `GspFwWprMetaV1` header says its 256-byte layout matches the original `GspFwWprMeta`; both interfaces use revision 1. The V1 type name alone does not explain this failure. The cause remains unresolved. Neither scratch variant was installed as the final driver.

The 610 IDB also maps firmware status codes to `NV_FWSECLIC` labels in `sub_4E8F238`. Its only caller queries GSP status IDs. This table does not consume SEC2 Booter mailbox0, so it does not identify the Booter error `0x1c`.

Final state after rollback is kernel `7.2.9-cmp50hx`, driver `610.43.03`, all three cards visible, RM issue-rate values full speed, 56 RT cores per card, and Gen2 links x16, x16, and x1. The EFI Boot0004 entry remains first in BootOrder with `fb=20g` for the 20 GiB card's false WPR latch.

## nv-uefi-unlocker v2.3.0-rc6 TU10x SS-only test (2026-12-29)

I generated the release's TU10x `ss` payload for the three-card host. The release archive SHA-256 matched its published `SHA256SUMS` entry. The maker used the installed NVIDIA GSP firmware `610.43.03` in badge mode and wrote only a five-second auto-run plus an Ubuntu chain target to `tx.ini`. No Gen3, TPC, or ReBAR arm was enabled. The one-time EFI application ran from a temporary Boot0005 entry; BootOrder remained unchanged before launch.

The loader attempted all three CMP 50HX cards: `0000:03:00.0`, `0000:04:00.0`, and `0000:06:00.0`. Each per-card log reported `FEAT_PLM=0xffffffff`, `SS0=0x88888888`, `SS1=0x8`, `READOUT_1=0`, and an intact canary after the GOP stage. It logged `TX: multi-GPU pass complete (3 target(s): 3 attempted, 0 skipped)`. The 20 GiB cards ended with `WPR2_LO=0x04fe0000`; the 10 GiB card ended with `WPR2_LO=0x027e0000`.

Linux then loaded the existing patched `610.43.03` modules, which rejected all three handoffs at `CMP50_STOCKFLOW_V551: SIGNED_EXACT_STATE_MISMATCH`. The custom stockflow driver expects its own WPR handoff state. It did not accept the state left by this EFI transaction, so `nvidia-smi` found no devices on that boot. This does not show that the EFI unlock transaction failed; the loader logged success for all three cards before handoff.

I rebooted through the known-good Boot0004 entry. The patched `610.43.03` driver returned with all three cards visible in P8. I removed Boot0005 and the temporary EFI files from the ESP. The original BootOrder is restored. Logs are under `/home/xrip/tmp/nvuu-rc6-test-20261229/` (`loader.log` and `post-rc6-kernel.log`). A follow-up test with an unpatched stock 610 driver is needed to check this loader's OS handoff.

## PR #81 Linux Gen3 activation test (2026-12-30)

PR #81 and the follow-up for per-card link limits are merged locally as `538f660` and `70e4b0b`. The complete patched `610.43.03` module stack built against `7.2.9-cmp50hx`; `nvidia-drm` stayed excluded for this kernel. The module reports `cmp50_pcie_gen3=1`. The Gen3 trainer and RM helper passed shell syntax and `-Werror` compilation checks, and the helper's read-only RM probe found all three GPUs.

The clean-boot service test passed on the links each card and its upstream port support:

- `0000:03:00.0` and upstream `0000:00:02.0` reached `8.0 GT/s x16`. Both report `EqualizationComplete+` and `EqualizationPhase1+`.
- `0000:04:00.0` and upstream `0000:00:03.0` reached `8.0 GT/s x16`. Both report `EqualizationComplete+` and `EqualizationPhase1+`.
- `0000:06:00.0` stayed at `5.0 GT/s x1`. Its upstream port `0000:00:1c.0` advertises only `5 GT/s x1`.

The trainer reports `CAP_LIMIT` for `0000:06:00.0` and preserves the two Gen3 links. The service reports `PASS_GEN3_TRAINED` because every card reached its GPU/upstream-supported target. The service is enabled, `cmp50hx-gen2.service` is disabled, all cards idle at P8, and the current module version is `610.43.03`. No NVRM Xid or AER error appeared on the tested links.

Two integration issues found during the test are fixed. Windows checkout line endings broke the extensionless shell script's shebang, so `.gitattributes` now keeps `linux-gen3/*` as LF. RM device instances can differ from Linux `/dev/nvidiaN` minors, so the RM helper reads the Linux minor by BDF before it opens the device node. The final service run and RM probe passed with these fixes. Artifacts are under `/home/xrip/tmp/pr81-review-20261230/` (`final-service.log`, `final-kernel.log`, `final-lspci.txt`, `final-rm-info.log`, and `final-nvidia-smi.csv`).
