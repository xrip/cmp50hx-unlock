"""Stage/restore probe161 with exact module hashes and idle checks."""
from pathlib import Path
import hashlib,json,os,shutil,subprocess,sys
ROOT=Path('/home/xrip/tmp/cmp50-sec2-fuse-window-tpc-mask-20261010')
KERNEL='7.2.9-cmp50hx';MODULES=Path('/lib/modules')/KERNEL/'updates';DEPLOY=ROOT/'deploy'
BASELINE={'nvidia.ko':'a74b83fc0be561b5267683df0e55ac63532d11606e6323b62851030b12566fd2','nvidia-uvm.ko':'1af2b204dd030e3f63b02764266e0702b00b32426f5719c07a9f32b8db69617b'}
def require(ok,msg):
 if not ok: raise RuntimeError(msg)
def digest(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def output(*args): return subprocess.check_output(args,text=True).strip()
def replace(folder,hashes):
 pending=[]
 try:
  for name,h in hashes.items():
   require(digest(folder/name)==h,'Input hash changed: '+name)
   tmp=MODULES/(name+'.probe161.tmp');require(not tmp.exists(),'Temp module exists')
   shutil.copyfile(folder/name,tmp);os.chmod(tmp,0o644);require(digest(tmp)==h,'Temp copy hash differs')
   pending.append((tmp,MODULES/name))
  for src,dst in pending: os.replace(src,dst)
  subprocess.run(['depmod','-a',KERNEL],check=True)
  require(all(digest(MODULES/n)==h for n,h in hashes.items()),'Installed module hash differs')
 finally:
  for tmp,_ in pending:
   if tmp.exists(): tmp.unlink()
require(os.geteuid()==0,'Run through sudo');require(os.uname().release==KERNEL,'Kernel changed')
require(len(sys.argv)==2 and sys.argv[1] in ('stage','restore'),'Use stage or restore')
candidate=json.loads((ROOT/'candidate-hashes.json').read_text())
if sys.argv[1]=='stage':
 require(not DEPLOY.exists(),'Backup already exists')
 require(all(digest(MODULES/n)==h for n,h in BASELINE.items()),'Current driver differs')
 initrd=output('lsinitramfs','/boot/initrd.img-'+KERNEL)
 require(not any(l.endswith(('/nvidia.ko','/nvidia-uvm.ko','/nvidia-modeset.ko','/nvidia-drm.ko')) for l in initrd.splitlines()),'NVIDIA in initramfs')
 busy=output('nvidia-smi','--query-gpu=utilization.gpu,memory.used','--format=csv,noheader,nounits')
 require(all(all(int(v.strip())==0 for v in row.split(',')) for row in busy.splitlines()),'GPU is busy')
 require(not output('nvidia-smi','--query-compute-apps=pid','--format=csv,noheader'),'Compute process active')
 for n in BASELINE:
  stem=n[:-3];require(Path(output('modinfo','-n',stem))==MODULES/n,'Module path changed')
  p=ROOT/'probe-modules'/n;require(output('modinfo','-F','version',str(p))=='610.43.03','Driver version differs')
  require(output('modinfo','-F','vermagic',str(p)).split()[0]==KERNEL,'Kernel ABI differs')
  signer=output('modinfo','-F','signer',str(MODULES/n));require(not signer or output('modinfo','-F','signer',str(p))==signer,'Signer differs')
 binary=(ROOT/'probe-modules/nvidia.ko').read_bytes()
 for m in (b'CMP50_SEC2_FUSE_WINDOW_BEFORE_V161',b'CMP50_SEC2_FUSE_WINDOW_PAYLOAD_V161',b'CMP50_SEC2_FUSE_WINDOW_RESULT_V161',b'CMP50_SEC2_FUSE_WINDOW_ACCEPTED_V161'): require(m in binary,'Missing marker '+m.decode())
 (DEPLOY/'baseline').mkdir(parents=True)
 for n,h in BASELINE.items(): shutil.copy2(MODULES/n,DEPLOY/'baseline'/n);require(digest(DEPLOY/'baseline'/n)==h,'Backup differs')
 (DEPLOY/'before.json').write_text(json.dumps({'boot_id':Path('/proc/sys/kernel/random/boot_id').read_text().strip(),'baseline':BASELINE,'candidate':candidate},indent=2))
 try: replace(ROOT/'probe-modules',candidate)
 except BaseException: replace(DEPLOY/'baseline',BASELINE);raise
 print('PROBE161_STAGED; reboot required',flush=True)
else:
 require((DEPLOY/'before.json').exists(),'Backup absent')
 require(all(digest(MODULES/n) in (BASELINE[n],candidate[n]) for n in BASELINE),'Installed hash unexpected')
 replace(DEPLOY/'baseline',BASELINE);print('PROBE161_BASELINE_RESTORED_ON_DISK',flush=True)
print(json.dumps({n:digest(MODULES/n) for n in BASELINE}),flush=True)
