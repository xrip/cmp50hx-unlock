"""Use the proven three-write SEC2 reconfiguration gate on one TPC mask."""
from pathlib import Path
import difflib
import hashlib
import os
import shutil
import subprocess

ROOT=Path('/home/xrip/tmp/cmp50-sec2-fuse-window-tpc-mask-20261010')
BASE=Path('/home/xrip/tmp/cmp50-sec2-fresh-meta-gpc2-readback-20261010/source')
RELS=[Path('src/nvidia/src/kernel/gpu/gsp/kernel_gsp.c'),Path('src/nvidia/src/kernel/gpu/gsp/arch/turing/kernel_gsp_tu102.c')]
assert os.uname().release=='7.2.9-cmp50hx' and not (ROOT/'source').exists()
ROOT.mkdir(parents=True,exist_ok=True)
subprocess.run(['cp','-a','--reflink=auto',str(BASE),str(ROOT/'source')],check=True)
source=ROOT/'source'
link=source/'kernel-open/nvidia/nv-kernel.o_binary'
if link.is_symlink(): assert link.resolve().is_relative_to(source)

# Write in the order from the already hardware-proven SEC2/PTHERM experiment:
# RECONFIG_PLM 0x210D8=FF, target register, final gate 0x21040=1. Start this
# sequence while the stock signature has opened RESET_PLM and before owner
# release. Move the complete stock owner-release/read/cleanup tail by 0x90.
chain={
 0xBD08:0xCBD,0xBD0C:0,0xBD10:0,0xBD14:0,0xBD18:0x210D8,0xBD1C:0xCBD,
 0xBD20:0x1F89,0xBD24:0,0xBD28:0,0xBD2C:0,0xBD30:0xCBD,0xBD34:0x10AA,
 0xBD38:0xCBD,0xBD3C:0,0xBD40:0,0xBD44:0,0xBD48:0x21C38,0xBD4C:0xCBD,
 0xBD50:0x1F89,0xBD54:0,0xBD58:0,0xBD5C:1,0xBD60:0xCBD,0xBD64:0x10AA,
 0xBD68:0xCBD,0xBD6C:0,0xBD70:0,0xBD74:0,0xBD78:0x21040,0xBD7C:0xCBD,
 0xBD80:0x1F89,0xBD84:0,0xBD88:0,0xBD8C:0,0xBD90:0xCBD,0xBD94:0x10AA,
}
put='\n'.join('                _kgspCmp50PutU32(pSignatureVa,0x%X,0x%08XU);'%(a,b) for a,b in chain.items())
probe='''
        /* Probe161: repeat proven SEC2 RECONFIG_PLM/gate sequence for TPC0. */
        if ((gpuGetBus(pGpu)==3U) && (gpuGetDevice(pGpu)==0U))
        {
            NvU32 reconfigPlmBefore=GPU_REG_RD32(pGpu,0x000210D8U);
            NvU32 rawBefore=GPU_REG_RD32(pGpu,0x00021C38U);
            NV_PRINTF(LEVEL_ERROR,"CMP50_SEC2_FUSE_WINDOW_BEFORE_V161: bus=3 plm=%08x raw=%08x\\n",reconfigPlmBefore,rawBefore);
            if ((reconfigPlmBefore==0xFFFFFF8FU) && (rawBefore==1U))
            {
                if (signatureMemdescSize<0xBE04U) { status=NV_ERR_INSUFFICIENT_RESOURCES; goto fail_alloc; }
                NvU32 cleanupTail[26];
                portMemCopy(cleanupTail,sizeof(cleanupTail),((NvU8*)pSignatureVa)+0xBD08,sizeof(cleanupTail));
                cleanupTail[15]=0x00021C38U; /* post-release native reader BAR0 address */
                portMemCopy(((NvU8*)pSignatureVa)+0xBD98,sizeof(cleanupTail),cleanupTail,sizeof(cleanupTail));
                _kgspCmp50PutU32(pSignatureVa,0xBCFC,0x000000FFU); /* seed first 210D8 write value */
'''+put+'''
                NV_PRINTF(LEVEL_ERROR,"CMP50_SEC2_FUSE_WINDOW_PAYLOAD_V161: target=21c38 value=0 plm=210d8 gate=21040 cleanup_shift=90\\n");
            }
        }
'''
path=source/RELS[0];text=path.read_text();anchor='\n#if 0\n        /* V249'
assert text.count(anchor)==1
text=text.replace(anchor,'\n'+probe+anchor);path.write_text(text)

# The relocated native reader sinks raw TPC0 into mailbox0. Accept GSP startup
# only if that read confirms the host BAR0 register is zero.
path=source/RELS[1];text=path.read_text();start=text.index('    /* Probe154: accept the read result');end=text.index('    pFreshVa = memdescMapInternal',start)
recovery='''    if ((gpuGetBus(pGpu)==3U) && (gpuGetDevice(pGpu)==0U))
    {
        NvU32 secMailbox0=GPU_REG_RD32(pGpu,0x00840040U);
        NvU32 rawAfter=GPU_REG_RD32(pGpu,0x00021C38U);
        NV_PRINTF(LEVEL_ERROR,"CMP50_SEC2_FUSE_WINDOW_RESULT_V161: bus=3 status=%x mailbox0=%08x rawAfter=%08x\\n",bootStatus,secMailbox0,rawAfter);
        if ((rawAfter==0U) && (secMailbox0==0U))
        {
            bootStatus=NV_OK;
            NV_PRINTF(LEVEL_ERROR,"CMP50_SEC2_FUSE_WINDOW_ACCEPTED_V161: bus=3 raw=0\\n");
        }
    }
    else if ((gpuGetBus(pGpu)==4U) && (gpuGetDevice(pGpu)==0U))
    {
        NvU32 secMailbox0=GPU_REG_RD32(pGpu,0x00840040U);
        NvU32 hostMask=GPU_REG_RD32(pGpu,0x00021C40U);
        if (secMailbox0==hostMask)
        {
            if(secMailbox0!=0U) GPU_REG_WR32(pGpu,0x00840040U,0U);
            bootStatus=NV_OK;
        }
    }

'''
text=text[:start]+recovery+text[end:];path.write_text(text)

patch=''.join(''.join(difflib.unified_diff((BASE/r).read_text().splitlines(True),(source/r).read_text().splitlines(True),fromfile='a/'+str(r),tofile='b/'+str(r))) for r in RELS)
(ROOT/'probe-source.patch').write_text(patch)
(ROOT/'chain.json').write_text(__import__('json').dumps({hex(a):hex(b) for a,b in chain.items()},indent=2))
with (ROOT/'clean.log').open('w') as f: subprocess.run(['make','clean'],cwd=source,stdout=f,stderr=subprocess.STDOUT,check=True)
with (ROOT/'build.log').open('w') as f: subprocess.run(['make','-j8','modules','KERNEL_UNAME=7.2.9-cmp50hx','NV_KERNEL_MODULES=nvidia nvidia-uvm'],cwd=source,stdout=f,stderr=subprocess.STDOUT,check=True)
(ROOT/'probe-modules').mkdir();hashes={}
for name in ['nvidia.ko','nvidia-uvm.ko']:
 dst=ROOT/'probe-modules'/name;shutil.copy2(source/'kernel-open'/name,dst);hashes[name]=hashlib.sha256(dst.read_bytes()).hexdigest()
binary=(ROOT/'probe-modules/nvidia.ko').read_bytes()
for marker in [b'CMP50_SEC2_FUSE_WINDOW_BEFORE_V161',b'CMP50_SEC2_FUSE_WINDOW_PAYLOAD_V161',b'CMP50_SEC2_FUSE_WINDOW_RESULT_V161',b'CMP50_SEC2_FUSE_WINDOW_ACCEPTED_V161']:
 assert marker in binary
(ROOT/'candidate-hashes.json').write_text(__import__('json').dumps(hashes,indent=2))
print(__import__('json').dumps(hashes),flush=True)
