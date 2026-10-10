"""Short bounded SM-ID census through the CUDA driver API on each GPU.

Three 4096-block launches record actual execution IDs. Coverage is empirical;
reported SM count alone is not used as proof of active execution.
"""
import ctypes as ct
import json
from pathlib import Path

PTX = b"""
.version 7.0
.target sm_75
.address_size 64
.visible .entry census(.param .u64 output)
{
    .reg .pred p;
    .reg .b32 r<6>;
    .reg .b64 d<6>;
    mov.u32 r0, %tid.x;
    setp.ne.u32 p, r0, 0;
    @p bra finish;
    ld.param.u64 d0, [output];
    mov.u32 r1, %smid;
    mov.u32 r2, %nsmid;
    add.u64 d1, d0, 1024;
    st.global.u32 [d1], r2;
    add.u64 d1, d0, 1028;
    atom.global.max.u32 r3, [d1], r1;
    setp.ge.u32 p, r1, 256;
    @p bra finish;
    mul.wide.u32 d1, r1, 4;
    add.u64 d1, d0, d1;
    atom.global.add.u32 r3, [d1], 1;
    mov.u64 d2, %clock64;
wait_loop:
    mov.u64 d3, %clock64;
    sub.u64 d4, d3, d2;
    setp.lt.u64 p, d4, 250000;
    @p bra wait_loop;
finish:
    ret;
}
"""
lib = ct.CDLL("libcuda.so.1")
signatures = {
    "cuInit": [ct.c_uint],
    "cuDeviceGetCount": [ct.POINTER(ct.c_int)],
    "cuDeviceGet": [ct.POINTER(ct.c_int), ct.c_int],
    "cuDeviceGetAttribute": [ct.POINTER(ct.c_int), ct.c_int, ct.c_int],
    "cuDeviceGetPCIBusId": [ct.c_char_p, ct.c_int, ct.c_int],
    "cuCtxCreate_v2": [ct.POINTER(ct.c_void_p), ct.c_uint, ct.c_int],
    "cuCtxDestroy_v2": [ct.c_void_p],
    "cuMemAlloc_v2": [ct.POINTER(ct.c_uint64), ct.c_size_t],
    "cuMemcpyHtoD_v2": [ct.c_uint64, ct.c_void_p, ct.c_size_t],
    "cuMemcpyDtoH_v2": [ct.c_void_p, ct.c_uint64, ct.c_size_t],
    "cuModuleLoadData": [ct.POINTER(ct.c_void_p), ct.c_void_p],
    "cuModuleGetFunction": [ct.POINTER(ct.c_void_p), ct.c_void_p, ct.c_char_p],
    "cuLaunchKernel": [ct.c_void_p] + [ct.c_uint] * 7 + [ct.c_void_p, ct.POINTER(ct.c_void_p), ct.c_void_p],
    "cuCtxSynchronize": [],
}
for name, args in signatures.items():
    function = getattr(lib, name)
    function.argtypes = args
    function.restype = ct.c_int


def checked(name, *args):
    code = getattr(lib, name)(*args)
    if code:
        raise RuntimeError(name + " returned CUDA error " + str(code))


checked("cuInit", 0)
count = ct.c_int()
checked("cuDeviceGetCount", ct.byref(count))
rows = []
for ordinal in range(count.value):
    device, reported = ct.c_int(), ct.c_int()
    bdf = ct.create_string_buffer(32)
    checked("cuDeviceGet", ct.byref(device), ordinal)
    checked("cuDeviceGetAttribute", ct.byref(reported), 16, device.value)
    checked("cuDeviceGetPCIBusId", bdf, len(bdf), device.value)
    context, module, function = ct.c_void_p(), ct.c_void_p(), ct.c_void_p()
    checked("cuCtxCreate_v2", ct.byref(context), 0, device.value)
    try:
        host = (ct.c_uint32 * 258)()
        pointer = ct.c_uint64()
        checked("cuMemAlloc_v2", ct.byref(pointer), ct.sizeof(host))
        checked("cuMemcpyHtoD_v2", pointer.value, host, ct.sizeof(host))
        image = ct.create_string_buffer(PTX)
        checked("cuModuleLoadData", ct.byref(module), image)
        checked("cuModuleGetFunction", ct.byref(function), module, b"census")
        arguments = (ct.c_void_p * 1)(ct.cast(ct.byref(pointer), ct.c_void_p))
        coverage = []
        for _ in range(3):
            checked("cuLaunchKernel", function, 4096, 1, 1, 128, 1, 1, 0, None, arguments, None)
            checked("cuCtxSynchronize")
            checked("cuMemcpyDtoH_v2", host, pointer.value, ct.sizeof(host))
            coverage.append(sum(value != 0 for value in host[:256]))
        if host[257] >= 256:
            raise RuntimeError("SM-ID buffer is too small")
        rows.append({
            "bdf": bdf.value.decode(), "reported_sm_count": reported.value,
            "observed_sm_count": coverage[-1], "coverage_after_each_pass": coverage,
            "ptx_nsmid": host[256], "sm_ids": [index for index, value in enumerate(host[:256]) if value],
            "block_observations": sum(host[:256]),
        })
    finally:
        checked("cuCtxDestroy_v2", context)
print(json.dumps({"boot_id": Path("/proc/sys/kernel/random/boot_id").read_text().strip(), "cards": rows}, indent=2))
