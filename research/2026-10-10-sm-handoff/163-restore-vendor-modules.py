"""Restore verified vendor 610.43.03 modules before handing off the host."""
from pathlib import Path
import hashlib
import os
import subprocess

kernel='7.2.9-cmp50hx'
module_dir=Path('/lib/modules')/kernel/'updates'
stock_dir=Path('/home/xrip/tmp/cmp50-gpc-count6-20261009/deploy/stock')
expected_current={'nvidia.ko':'a74b83fc0be561b5267683df0e55ac63532d11606e6323b62851030b12566fd2','nvidia-uvm.ko':'1af2b204dd030e3f63b02764266e0702b00b32426f5719c07a9f32b8db69617b'}
expected_stock={'nvidia.ko':'4ab5759bc3c314b92ab39267f77e837a6af81cd2fc3e3ea9ce73f7b98ad0d937','nvidia-uvm.ko':'0c23d098ff50e737b9d10e5a7af30a9cefc7d505c1fd41c08909ded8cf2924e9'}
assert os.geteuid()==0 and os.uname().release==kernel
def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest()
assert all(sha(module_dir/n)==h for n,h in expected_current.items()),'Installed probe modules changed'
assert all(sha(stock_dir/n)==h for n,h in expected_stock.items()),'Vendor backup hash differs'
temps=[]
try:
    for name,h in expected_stock.items():
        tmp=module_dir/(name+'.vendor-restore.tmp')
        assert not tmp.exists()
        tmp.write_bytes((stock_dir/name).read_bytes())
        os.chmod(tmp,0o644)
        assert sha(tmp)==h
        temps.append((tmp,module_dir/name))
    for src,dst in temps: os.replace(src,dst)
    subprocess.run(['depmod','-a',kernel],check=True)
    assert all(sha(module_dir/n)==h for n,h in expected_stock.items())
    print('VENDOR_MODULES_RESTORED',expected_stock,flush=True)
finally:
    for tmp,_ in temps:
        if tmp.exists(): tmp.unlink()
