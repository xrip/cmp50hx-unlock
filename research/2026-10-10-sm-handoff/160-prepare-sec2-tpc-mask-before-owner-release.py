"""Clear one TPC disable bit in the open Booter PLM window, then read it back."""
from pathlib import Path
import difflib
import hashlib
import json
import os
import shutil
import subprocess

ROOT = Path('/home/xrip/tmp/cmp50-sec2-tpc-mask-plm-before-owner-release-20261010')
BASE = Path('/home/xrip/tmp/cmp50-sec2-fresh-meta-gpc2-readback-20261010/source')
RELS = [Path('src/nvidia/src/kernel/gpu/gsp/kernel_gsp.c'),
        Path('src/nvidia/src/kernel/gpu/gsp/arch/turing/kernel_gsp_tu102.c')]
assert os.uname().release == '7.2.9-cmp50hx'
assert not (ROOT/'source').exists()
ROOT.mkdir(parents=True, exist_ok=True)
subprocess.run(['cp','-a','--reflink=auto',str(BASE),str(ROOT/'source')],check=True)
source=ROOT/'source'
link=source/'kernel-open/nvidia/nv-kernel.o_binary'
if link.is_symlink():
    assert link.resolve().is_relative_to(source)

# Keep the already validated BDF04 GPC2 read control. Insert the BDF03 mask
# write at BD08, directly after stock opens SEC2 RESET_PLM at BD04 and before
# the owner-release call. Relocate the stock release frame by 0x30 bytes.
frames={
  0xBD08:0xCBD, 0xBD0C:0, 0xBD10:0, 0xBD14:0, 0xBD18:0x21C38,
  0xBD1C:0xCBD, 0xBD20:0x1F89, 0xBD24:0, 0xBD28:0, 0xBD2C:0,
  0xBD30:0xCBD, 0xBD34:0x10AA,
  0xBD38:0x5FF, 0xBD3C:0, 0xBD40:0, 0xBD44:0, 0xBD48:0x8E18,
  0xBD4C:0xC2, 0xBD50:0, 0xBD54:0, 0xBD58:0xCBD, 0xBD5C:0xD27,
  0xBD60:0, 0xBD64:0, 0xBD68:0, 0xBD6C:0, 0xBD70:0,
  0xBD74:0x21C38, 0xBD78:0, 0xBD7C:0xCBD,
  0xBD80:0xCBD, 0xBD84:0, 0xBD88:0, 0xBD8C:0, 0xBD90:0,
  0xBD94:0xCBD, 0xBD98:0x1196, 0xBD9C:0x1CDD, 0xBDA0:0x7C43,
}
payload='''
        /* Probe160: clear BDF03 GPC0 disable bit while RESET_PLM is open. */
        if ((gpuGetBus(pGpu) == 3U) && (gpuGetDevice(pGpu) == 0U))
        {
            NvU32 rawBefore = GPU_REG_RD32(pGpu,0x00021C38U);
            NV_PRINTF(LEVEL_ERROR,"CMP50_SEC2_TPC_MASK_BEFORE_V160: bus=%u raw=%08x\\n",gpuGetBus(pGpu),rawBefore);
            if ((rawBefore == 0x00000001U) && (signatureMemdescSize<0xBDA4U)) { status=NV_ERR_INSUFFICIENT_RESOURCES; goto fail_alloc; }
            if (rawBefore == 0x00000001U)
            {
'''+''.join('                _kgspCmp50PutU32(pSignatureVa,0x%X,0x%08XU);\n'%(k,v) for k,v in frames.items())+'''                NV_PRINTF(LEVEL_ERROR,"CMP50_SEC2_TPC_MASK_PAYLOAD_V160: bus=3 before=1 address=21c38 value=0 PLM-window=bd04-to-owner-release\\n");
            }
        }
'''
path=source/RELS[0]
text=path.read_text()
anchor='\n#if 0\n        /* V249'
assert text.count(anchor)==1
text=text.replace(anchor,'\n'+payload+anchor)
path.write_text(text)

# Accept only the exact post-write value. A failed write leaves bit0 set and
# must not be converted into a successful GSP start.
path=source/RELS[1]
text=path.read_text()
start=text.index('    /* Probe154: accept the read result')
end=text.index('    pFreshVa = memdescMapInternal',start)
recovery='''    if ((gpuGetBus(pGpu)==3U) && (gpuGetDevice(pGpu)==0U))
    {
        NvU32 secMailbox0=GPU_REG_RD32(pGpu,0x00840040U);
        NvU32 rawAfter=GPU_REG_RD32(pGpu,0x00021C38U);
        NV_PRINTF(LEVEL_ERROR,"CMP50_SEC2_TPC_MASK_RESULT_V160: bus=3 status=%x mailbox0=%08x rawAfter=%08x expected=0\\n",bootStatus,secMailbox0,rawAfter);
        if ((rawAfter==0U) && (secMailbox0==0U))
        {
            bootStatus=NV_OK;
            NV_PRINTF(LEVEL_ERROR,"CMP50_SEC2_TPC_MASK_ACCEPTED_V160: bus=3 raw=0\\n");
        }
    }
    else if ((gpuGetBus(pGpu)==4U) && (gpuGetDevice(pGpu)==0U))
    {
        NvU32 secMailbox0=GPU_REG_RD32(pGpu,0x00840040U);
        NvU32 hostMask=GPU_REG_RD32(pGpu,0x00021C40U);
        if (secMailbox0==hostMask)
        {
            if (secMailbox0!=0U) GPU_REG_WR32(pGpu,0x00840040U,0U);
            bootStatus=NV_OK;
        }
    }

'''
text=text[:start]+recovery+text[end:]
path.write_text(text)

patch=''.join(''.join(difflib.unified_diff((BASE/r).read_text().splitlines(True),
            (source/r).read_text().splitlines(True),fromfile='a/'+str(r),tofile='b/'+str(r))) for r in RELS)
(ROOT/'probe-source.patch').write_text(patch)
(ROOT/'frames.json').write_text(json.dumps({hex(k):hex(v) for k,v in frames.items()},indent=2))
base_text=(BASE/RELS[0]).read_text()
assert '_kgspCmp50PutU32(pSignatureVa, 0xBCFC, 0x00000000U);' in base_text
assert '_kgspCmp50PutU32(pSignatureVa, 0xBD04, 0x000010AAU);' in base_text
assert all(('0x%X'%a) in payload for a in (0xBD08,0xBD18,0xBD20,0xBD34,0xBD38,0xBD5C,0xBD74,0xBD98))
with (ROOT/'clean.log').open('w') as f:
    subprocess.run(['make','clean'],cwd=source,stdout=f,stderr=subprocess.STDOUT,check=True)
with (ROOT/'build.log').open('w') as f:
    subprocess.run(['make','-j8','modules','KERNEL_UNAME=7.2.9-cmp50hx','NV_KERNEL_MODULES=nvidia nvidia-uvm'],cwd=source,stdout=f,stderr=subprocess.STDOUT,check=True)
(ROOT/'probe-modules').mkdir()
hashes={}
for name in ['nvidia.ko','nvidia-uvm.ko']:
    dst=ROOT/'probe-modules'/name
    shutil.copy2(source/'kernel-open'/name,dst)
    hashes[name]=hashlib.sha256(dst.read_bytes()).hexdigest()
binary=(ROOT/'probe-modules/nvidia.ko').read_bytes()
for marker in [b'CMP50_SEC2_TPC_MASK_BEFORE_V160',b'CMP50_SEC2_TPC_MASK_PAYLOAD_V160',b'CMP50_SEC2_TPC_MASK_RESULT_V160',b'CMP50_SEC2_TPC_MASK_ACCEPTED_V160']:
    assert marker in binary
for marker in [b'CMP50_SEC2_NATIVE_WR_RD_PAYLOAD_V159',b'CMP50_GPC_COUNT6_409604']:
    assert marker not in binary
(ROOT/'candidate-hashes.json').write_text(json.dumps(hashes,indent=2))
print(json.dumps(hashes),flush=True)
