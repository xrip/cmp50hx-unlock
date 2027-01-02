#define _GNU_SOURCE
#include <cuda.h>
#include <stdbool.h>
#include <cufile.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "read.inc"

int main(int argc, char **argv)
{
    CUcontext ctx;
    CUdevice gpu;
    CUdeviceptr ptr;
    char pci[32];
    if (argc != 2 || cuInit(0) || cuDeviceGet(&gpu, atoi(argv[1])) ||
        cuDeviceGetPCIBusId(pci, sizeof pci, gpu) || cuCtxCreate(&ctx, NULL, 0, gpu))
        return 1;
    int failed = 1;
    bool compat = true;
    printf("GPU %s\n", pci);
    if (cuMemAlloc(&ptr, 2097152)) goto done;
    if (cuFileSetParameterBool(CUFILE_PARAM_PROPERTIES_ALLOW_COMPAT_MODE, false).err ||
        cuFileGetParameterBool(CUFILE_PARAM_PROPERTIES_ALLOW_COMPAT_MODE, &compat).err ||
        compat || cuFileDriverOpen().err) goto release;
    puts("compat=0");
    failed = verify_read(ptr, ctx);
    if (cuFileDriverClose().err) failed = 1;
release:
    if (cuMemFree(ptr)) failed = 1;
done:
    if (cuCtxDestroy(ctx)) failed = 1;
    return failed;
}
