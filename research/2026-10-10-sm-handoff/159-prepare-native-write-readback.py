"""Positive control for the recovered native BAR0 writer/readback chain."""
from pathlib import Path
import difflib
import hashlib
import json
import os
import shutil
import subprocess

ROOT = Path('/home/xrip/tmp/cmp50-sec2-native-write-readback-20261010')
BASE = Path('/home/xrip/tmp/cmp50-sec2-fresh-meta-gpc2-readback-20261010/source')
RELS = [Path('src/nvidia/src/kernel/gpu/gsp/kernel_gsp.c'),
        Path('src/nvidia/src/kernel/gpu/gsp/arch/turing/kernel_gsp_tu102.c'),
        Path('src/nvidia/src/kernel/gpu/gsp/arch/turing/kernel_gsp_booter_tu102.c')]
assert os.uname().release == '7.2.9-cmp50hx'
assert not (ROOT / 'source').exists()
ROOT.mkdir(parents=True, exist_ok=True)
subprocess.run(['cp', '-a', '--reflink=auto', str(BASE), str(ROOT / 'source')], check=True)
source = ROOT / 'source'
link = source / 'kernel-open/nvidia/nv-kernel.o_binary'
if link.is_symlink():
    assert link.resolve().is_relative_to(source)

path = source / RELS[0]
text = path.read_text()
start = text.index('        /* Probe158: read GPC2')
end = text.index('\n#if 0\n        /* V249', start)
control = text[start:end]
old_gate = '''if (((gpuGetBus(pGpu) == 3U) || (gpuGetBus(pGpu) == 4U)) &&
            (gpuGetDevice(pGpu) == 0U))'''
assert control.count(old_gate) == 1
control = control.replace(old_gate, 'if ((gpuGetBus(pGpu) == 4U) && (gpuGetDevice(pGpu) == 0U))')
frame = {
    0xBD44: 0x159C0DE1,  # r0 input to CBD: write value
    0xBD50: 0xCBD, 0xBD54: 0, 0xBD58: 0, 0xBD5C: 0,
    0xBD60: 0x840040, 0xBD64: 0xCBD, 0xBD68: 0x1F89,
    0xBD6C: 0, 0xBD70: 0, 0xBD74: 0x840040, 0xBD78: 0xCBD,
    0xBD7C: 0x10AA,  # native writer r10=address, r11=value
    0xBD80: 0xCBD, 0xBD84: 0, 0xBD88: 0, 0xBD8C: 0, 0xBD90: 0,
    0xBD94: 0xCBD, 0xBD98: 0x1196,  # reload r0 address, then read
    0xBD9C: 0x1CDD, 0xBDA0: 0x7C43,
}
puts = '\n'.join('            _kgspCmp50PutU32(pSignatureVa,0x%X,0x%08XU);' % item
                 for item in frame.items())
probe = '''
        /* Probe159: BDF03 native BAR0 write/read positive control. */
        if ((gpuGetBus(pGpu) == 3U) && (gpuGetDevice(pGpu) == 0U))
        {
            if (signatureMemdescSize<0xBDA4U) { status=NV_ERR_INSUFFICIENT_RESOURCES; goto fail_alloc; }
''' + puts + '''
            NV_PRINTF(LEVEL_ERROR,"CMP50_SEC2_NATIVE_WR_RD_PAYLOAD_V159: bus=%u target=840040 value=159c0de1 writer=10aa reader=1196\\n",gpuGetBus(pGpu));
        }
'''
text = text[:start] + control + probe + text[end:]
path.write_text(text)

path = source / RELS[1]
text = path.read_text()
start = text.index('    /* Probe154: accept the read result')
end = text.index('    pFreshVa = memdescMapInternal', start)
recovery = '''    /* BDF03 positive control: accept only the exact native readback marker. */
    if ((gpuGetBus(pGpu)==3U) && (gpuGetDevice(pGpu)==0U))
    {
        NvU32 secMailbox0 = GPU_REG_RD32(pGpu,0x00840040U);
        NV_PRINTF(LEVEL_ERROR,"CMP50_SEC2_NATIVE_WR_RD_RESULT_V159: bus=%u status=%x mailbox0=%08x expected=159c0de1\\n",gpuGetBus(pGpu),bootStatus,secMailbox0);
        if (secMailbox0==0x159C0DE1U)
        {
            GPU_REG_WR32(pGpu,0x00840040U,0U);
            bootStatus=NV_OK;
            NV_PRINTF(LEVEL_ERROR,"CMP50_SEC2_NATIVE_WR_RD_ACCEPTED_V159: bus=%u\\n",gpuGetBus(pGpu));
        }
    }
    else if ((gpuGetBus(pGpu)==4U) && (gpuGetDevice(pGpu)==0U))
    {
        NvU32 secMailbox0 = GPU_REG_RD32(pGpu,0x00840040U);
        NvU32 hostMask = GPU_REG_RD32(pGpu,0x00021C40U);
        NV_PRINTF(LEVEL_ERROR,"CMP50_SEC2_GPC2_CONTROL_V159: bus=%u status=%x mailbox0=%08x hostMask=%08x\\n",gpuGetBus(pGpu),bootStatus,secMailbox0,hostMask);
        if (secMailbox0==hostMask)
        {
            if (secMailbox0!=0U) GPU_REG_WR32(pGpu,0x00840040U,0U);
            bootStatus=NV_OK;
        }
    }

'''
text = text[:start] + recovery + text[end:]
path.write_text(text)
patch = ''.join(''.join(difflib.unified_diff((BASE/r).read_text().splitlines(True),
                   (source/r).read_text().splitlines(True), fromfile='a/'+str(r), tofile='b/'+str(r))) for r in RELS)
(ROOT / 'probe-source.patch').write_text(patch)
(ROOT / 'frame.json').write_text(json.dumps({hex(k):hex(v) for k,v in frame.items()},indent=2))
with (ROOT/'clean.log').open('w') as f:
    subprocess.run(['make','clean'],cwd=source,stdout=f,stderr=subprocess.STDOUT,check=True)
with (ROOT/'build.log').open('w') as f:
    subprocess.run(['make','-j8','modules','KERNEL_UNAME=7.2.9-cmp50hx','NV_KERNEL_MODULES=nvidia nvidia-uvm'],cwd=source,stdout=f,stderr=subprocess.STDOUT,check=True)
(ROOT/'probe-modules').mkdir()
hashes = {}
for name in ['nvidia.ko','nvidia-uvm.ko']:
    dst = ROOT/'probe-modules'/name
    shutil.copy2(source/'kernel-open'/name,dst)
    hashes[name] = hashlib.sha256(dst.read_bytes()).hexdigest()
binary = (ROOT/'probe-modules/nvidia.ko').read_bytes()
for marker in [b'CMP50_SEC2_NATIVE_WR_RD_PAYLOAD_V159', b'CMP50_SEC2_NATIVE_WR_RD_RESULT_V159', b'CMP50_SEC2_NATIVE_WR_RD_ACCEPTED_V159']:
    assert marker in binary
(ROOT/'candidate-hashes.json').write_text(json.dumps(hashes,indent=2))
print(json.dumps(hashes),flush=True)
