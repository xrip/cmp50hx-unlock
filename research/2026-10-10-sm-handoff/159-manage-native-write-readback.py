"""Stage/restore probe159 with the exact current research modules as baseline."""
from pathlib import Path
import hashlib
import json
import os
import shutil
import subprocess
import sys

ROOT = Path('/home/xrip/tmp/cmp50-sec2-native-write-readback-20261010')
KERNEL = '7.2.9-cmp50hx'
MODULES = Path('/lib/modules') / KERNEL / 'updates'
DEPLOY = ROOT / 'deploy'
BASELINE = {
    'nvidia.ko': 'a74b83fc0be561b5267683df0e55ac63532d11606e6323b62851030b12566fd2',
    'nvidia-uvm.ko': '1af2b204dd030e3f63b02764266e0702b00b32426f5719c07a9f32b8db69617b',
}

def require(ok, message):
    if not ok:
        raise RuntimeError(message)

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def output(*args):
    return subprocess.check_output(args,text=True).strip()

def replace(directory, hashes):
    pending=[]
    try:
        for name, expected in hashes.items():
            require(digest(directory/name)==expected,'Input hash changed: '+name)
            temp=MODULES/(name+'.probe159.tmp')
            require(not temp.exists(),'Temporary module already exists')
            shutil.copyfile(directory/name,temp)
            os.chmod(temp,0o644)
            require(digest(temp)==expected,'Copy hash differs')
            pending.append((temp,MODULES/name))
        for source,target in pending:
            os.replace(source,target)
        subprocess.run(['depmod','-a',KERNEL],check=True)
        require(all(digest(MODULES/n)==h for n,h in hashes.items()),'Installed hashes differ')
    finally:
        for temp,_ in pending:
            if temp.exists():
                temp.unlink()

require(os.geteuid()==0,'Run through sudo')
require(os.uname().release==KERNEL,'Kernel changed')
require(len(sys.argv)==2 and sys.argv[1] in ['stage','restore'],'Use stage or restore')
candidate=json.loads((ROOT/'candidate-hashes.json').read_text())
if sys.argv[1]=='stage':
    require(not DEPLOY.exists(),'Backup already exists')
    require(all(digest(MODULES/n)==h for n,h in BASELINE.items()),'Current research modules changed')
    initrd=output('lsinitramfs','/boot/initrd.img-'+KERNEL)
    require(not any(l.endswith(('/nvidia.ko','/nvidia-uvm.ko','/nvidia-modeset.ko','/nvidia-drm.ko')) for l in initrd.splitlines()),'NVIDIA in initramfs')
    busy=output('nvidia-smi','--query-gpu=utilization.gpu,memory.used','--format=csv,noheader,nounits')
    require(all(all(int(v.strip())==0 for v in row.split(',')) for row in busy.splitlines()),'GPU is busy')
    require(not output('nvidia-smi','--query-compute-apps=pid','--format=csv,noheader'),'Compute process is active')
    for name in BASELINE:
        stem=name[:-3]
        require(Path(output('modinfo','-n',stem))==MODULES/name,'Module path changed')
        target=ROOT/'probe-modules'/name
        require(output('modinfo','-F','version',str(target))=='610.43.03','Driver version differs')
        require(output('modinfo','-F','vermagic',str(target)).split()[0]==KERNEL,'Kernel ABI differs')
        signer=output('modinfo','-F','signer',str(MODULES/name))
        require(not signer or output('modinfo','-F','signer',str(target))==signer,'Signer differs')
    (DEPLOY/'baseline').mkdir(parents=True)
    for name,checksum in BASELINE.items():
        shutil.copy2(MODULES/name,DEPLOY/'baseline'/name)
        require(digest(DEPLOY/'baseline'/name)==checksum,'Backup differs')
    (DEPLOY/'before.json').write_text(json.dumps({'boot_id':Path('/proc/sys/kernel/random/boot_id').read_text().strip(),'baseline':BASELINE,'candidate':candidate},indent=2))
    try:
        replace(ROOT/'probe-modules',candidate)
    except BaseException:
        replace(DEPLOY/'baseline',BASELINE)
        raise
    print('PROBE159_STAGED_LIVE_MODULES_UNCHANGED',flush=True)
else:
    require((DEPLOY/'before.json').exists(),'Backup metadata absent')
    require(all(digest(MODULES/n) in [BASELINE[n],candidate[n]] for n in BASELINE),'Installed modules changed unexpectedly')
    replace(DEPLOY/'baseline',BASELINE)
    print('PROBE159_BASELINE_RESTORED_ON_DISK',flush=True)
print(json.dumps({n:digest(MODULES/n) for n in BASELINE}),flush=True)
