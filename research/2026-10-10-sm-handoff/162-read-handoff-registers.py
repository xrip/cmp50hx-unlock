"""Read current topology and SEC2 experiment registers through BAR0 only."""
import json
import mmap
import os
from datetime import datetime, timezone

result=[]
for bdf in ('0000:03:00.0','0000:04:00.0'):
    fd=os.open('/sys/bus/pci/devices/'+bdf+'/resource0',os.O_RDONLY)
    try:
        with mmap.mmap(fd,0x626000,access=mmap.ACCESS_READ) as bar:
            def rd(a): return int.from_bytes(bar[a:a+4],'little')
            result.append({
                'bdf':bdf,
                'gpc_disable':hex(rd(0x21C1C)),
                'tpc_disable_words':[hex(rd(0x21C38+4*g)) for g in range(6)],
                'hub_units_409604':hex(rd(0x409604)),
                'per_gpc_units_502608':[hex(rd(0x502608+0x8000*g)) for g in range(6)],
                'ring_gpc_count':rd(0x120078),
                'ring_status':hex(rd(0x120064)),
                'reconfig_plm_210d8':hex(rd(0x210D8)),
                'reconfig_gate_21040':hex(rd(0x21040)),
                'ctrl_opt_gpc_2181c':hex(rd(0x2181C)),
                'ptherm_mask_206f0':hex(rd(0x206F0)),
                'gpc_status_words_21a40':[hex(rd(0x21A40+4*g)) for g in range(6)],
            })
    finally:
        os.close(fd)
print(json.dumps({'utc':datetime.now(timezone.utc).isoformat(),'boot_id':open('/proc/sys/kernel/random/boot_id').read().strip(),'cards':result},indent=2))
