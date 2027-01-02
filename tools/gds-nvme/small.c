#define _GNU_SOURCE
#include <cuda.h>
#include <stdbool.h>
#include <cufile.h>
#include <fcntl.h>
#include <errno.h>
#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#define NV_ESC_RM_FREE 0x29
#define NV_ESC_RM_CONTROL 0x2a
#define NV_ESC_RM_ALLOC 0x2b
#define NV01_DEVICE_0 0x0080
#define NV20_SUBDEVICE_0 0x2080
#define FERMI_VASPACE_A 0x90f1
#define NV50_THIRD_PARTY_P2P 0x503c
#define NV503C_ALLOC_BAR1 0x00000001
#define NV503C_REGISTER_VA_SPACE 0x503c0102
#define NV503C_REGISTER_VIDMEM 0x503c0104

struct nvos00 {
    uint32_t hRoot;
    uint32_t hObjectParent;
    uint32_t hObjectOld;
    uint32_t status;
};

struct nvos21 {
    uint32_t hRoot;
    uint32_t hObjectParent;
    uint32_t hObjectNew;
    uint32_t hClass;
    uint64_t pAllocParms;
    uint32_t paramsSize;
    uint32_t status;
};

struct nvos54 {
    uint32_t hClient;
    uint32_t hObject;
    uint32_t cmd;
    uint32_t flags;
    uint64_t params;
    uint32_t paramsSize;
    uint32_t status;
};

struct nv503c_alloc {
    uint32_t flags;
};

struct nv503c_register_va {
    uint32_t hVASpace;
    uint32_t padding;
    uint64_t vaSpaceToken;
};

struct nv503c_register_vidmem {
    uint32_t hMemory;
    uint32_t padding;
    uint64_t address;
    uint64_t size;
    uint64_t offset;
};

static struct {
    int fd;
    uint32_t client;
    uint32_t device;
    uint32_t subdevice;
    uint32_t vaspace;

} rm;

static struct {
    uint32_t device;
    uint32_t subdevice;
    uint32_t vaspace;
} gpu_handles[16];
static size_t gpu_handle_count;

static int capture_memory;
static uint32_t captured_memory;


static int (*real_ioctl_fn)(int, unsigned long, ...) = NULL;

int ioctl(int fd, unsigned long request, ...)
{
    if (!real_ioctl_fn)
        real_ioctl_fn = (int (*)(int, unsigned long, ...))dlsym(RTLD_NEXT, "ioctl");
    if (!real_ioctl_fn) {
        errno = ENOSYS;
        return -1;
    }

    va_list args;
    va_start(args, request);
    void *arg = va_arg(args, void *);
    va_end(args);
    int result = real_ioctl_fn(fd, request, arg);
    if (result == 0 &&
        _IOC_TYPE(request) == 'F' &&
        _IOC_NR(request) == NV_ESC_RM_ALLOC &&
        arg != NULL) {
        struct nvos21 *p = (struct nvos21 *)arg;
        fprintf(stderr,
                "RM_ALLOC fd=%d root=%08x parent=%08x new=%08x class=%08x size=%u status=%08x\n",
                fd, p->hRoot, p->hObjectParent, p->hObjectNew, p->hClass,
                p->paramsSize, p->status);

        if (p->status == 0 && p->hClass == NV01_DEVICE_0 && p->hRoot != 0) {
            if (rm.client != p->hRoot) {
                memset(&rm, 0, sizeof(rm));
                memset(gpu_handles, 0, sizeof(gpu_handles));
                gpu_handle_count = 0;
                rm.client = p->hRoot;
                rm.fd = fd;
            }
            if (gpu_handle_count < sizeof(gpu_handles) / sizeof(gpu_handles[0]))
                gpu_handles[gpu_handle_count++].device = p->hObjectNew;
        }
        if (p->status == 0 && p->hClass == NV20_SUBDEVICE_0) {
            for (size_t i = 0; i < gpu_handle_count; i++) {
                if (gpu_handles[i].device == p->hObjectParent)
                    gpu_handles[i].subdevice = p->hObjectNew;
            }
        }
        if (p->status == 0 && p->hClass == FERMI_VASPACE_A) {
            for (size_t i = 0; i < gpu_handle_count; i++) {
                if (gpu_handles[i].device == p->hObjectParent &&
                    gpu_handles[i].vaspace == 0)
                    gpu_handles[i].vaspace = p->hObjectNew;
            }
        }
        if (capture_memory && p->status == 0 &&
            p->hClass != NV01_DEVICE_0 &&
            p->hClass != NV20_SUBDEVICE_0 &&
            p->hClass != FERMI_VASPACE_A) {
            captured_memory = p->hObjectNew;
            rm.device = p->hObjectParent;
            rm.fd = fd;
            for (size_t i = 0; i < gpu_handle_count; i++) {
                if (gpu_handles[i].device == rm.device) {
                    rm.subdevice = gpu_handles[i].subdevice;
                    rm.vaspace = gpu_handles[i].vaspace;
                    break;
                }
            }
        }
    }
    return result;
}
static int rm_alloc(uint32_t root, uint32_t parent, uint32_t object,
                    uint32_t class_id, void *params, uint32_t size)
{
    struct nvos21 p = {
        .hRoot = root,
        .hObjectParent = parent,
        .hObjectNew = object,
        .hClass = class_id,
        .pAllocParms = (uint64_t)(uintptr_t)params,
        .paramsSize = size,
    };
    if (ioctl(rm.fd, _IOWR('F', NV_ESC_RM_ALLOC, struct nvos21), &p) < 0)
        return -errno;
    return p.status == 0 ? 0 : -(int)p.status;
}

static int rm_control(uint32_t object, uint32_t command, void *params,
                      uint32_t size)
{
    struct nvos54 p = {
        .hClient = rm.client,
        .hObject = object,
        .cmd = command,
        .params = (uint64_t)(uintptr_t)params,
        .paramsSize = size,
    };
    if (ioctl(rm.fd, _IOWR('F', NV_ESC_RM_CONTROL, struct nvos54), &p) < 0)
        return -errno;
    return p.status == 0 ? 0 : -(int)p.status;
}

static int rm_free(uint32_t object)
{
    struct nvos00 p = {
        .hRoot = rm.client,
        .hObjectParent = rm.subdevice,
        .hObjectOld = object,
    };
    if (ioctl(rm.fd, _IOWR('F', NV_ESC_RM_FREE, struct nvos00), &p) < 0)
        return -errno;
    return p.status == 0 ? 0 : -(int)p.status;
}

#include "read.inc"
int main(int argc, char **argv)
{
    int device_index = argc > 1 ? atoi(argv[1]) : 0;

    CUdevice device;
    char pci_bus_id[32];
    CUcontext context = NULL;
    CUmemGenericAllocationHandle memory_handle = 0;
    CUdeviceptr address = 0;
    size_t granularity = 0;
    size_t size = 0;
    uint32_t p2p_object = 0x6d500001;
    int result = 1;
    int p2p_allocated = 0;
    int memory_registered = 0;
    int va_registered = 0;

    CUresult cu = cuInit(0);
    if (cu != CUDA_SUCCESS || cuDeviceGet(&device, device_index) != CUDA_SUCCESS ||
        cuDeviceGetPCIBusId(pci_bus_id, sizeof(pci_bus_id), device) != CUDA_SUCCESS ||
        cuCtxCreate(&context, NULL, 0, device) != CUDA_SUCCESS) {
        fprintf(stderr, "CUDA init or context creation failed: %d\n", cu);
        return 1;
    }

    CUmemAllocationProp prop;
    memset(&prop, 0, sizeof(prop));
    prop.type = CU_MEM_ALLOCATION_TYPE_PINNED;
    prop.location.type = CU_MEM_LOCATION_TYPE_DEVICE;
    prop.location.id = device;

    if (cuMemGetAllocationGranularity(&granularity, &prop,
                                      CU_MEM_ALLOC_GRANULARITY_MINIMUM) != CUDA_SUCCESS ||
        granularity == 0) {
        fprintf(stderr, "VMM granularity query failed\n");
        goto cleanup;
    }
    size = granularity;
    if (cuMemAddressReserve(&address, size, granularity, 0, 0) != CUDA_SUCCESS) {
        fprintf(stderr, "VMM address reservation failed\n");
        goto cleanup;
    }
    capture_memory = 1;
    CUresult create_result = cuMemCreate(&memory_handle, size, &prop, 0);
    capture_memory = 0;
    if (create_result != CUDA_SUCCESS ||
        cuMemMap(address, size, 0, memory_handle, 0) != CUDA_SUCCESS) {
        fprintf(stderr, "VMM allocation failed: %d\n", create_result);
        goto cleanup;
    }

    CUmemAccessDesc access;
    memset(&access, 0, sizeof(access));
    access.location.type = CU_MEM_LOCATION_TYPE_DEVICE;
    access.location.id = device;
    access.flags = CU_MEM_ACCESS_FLAGS_PROT_READWRITE;
    if (cuMemSetAccess(address, size, &access, 1) != CUDA_SUCCESS) {
        fprintf(stderr, "VMM access setup failed\n");
        goto cleanup;
    }

    if (!rm.fd || !rm.client || !rm.device || !rm.subdevice || !rm.vaspace ||
        !captured_memory) {
        fprintf(stderr,
                "missing RM handles: fd=%d client=%08x device=%08x subdevice=%08x va=%08x memory=%08x\n",
                rm.fd, rm.client, rm.device, rm.subdevice, rm.vaspace,
                captured_memory);
        goto cleanup;
    }

    fprintf(stderr, "CUDA device=%d PCI=%s RM device=%08x subdevice=%08x vaspace=%08x memory=%08x\\n", device_index, pci_bus_id, rm.device, rm.subdevice, rm.vaspace, captured_memory);
    struct nv503c_alloc alloc = {.flags = NV503C_ALLOC_BAR1};
    int status = rm_alloc(rm.client, rm.subdevice, p2p_object,
                          NV50_THIRD_PARTY_P2P, &alloc, sizeof(alloc));
    if (status != 0) {
        fprintf(stderr, "NV503C allocation failed: %d\n", status);
        goto cleanup;
    }
    p2p_allocated = 1;

    struct nv503c_register_va register_va = {.hVASpace = rm.vaspace};
    status = rm_control(p2p_object, NV503C_REGISTER_VA_SPACE,
                        &register_va, sizeof(register_va));
    if (status != 0) {
        fprintf(stderr, "NV503C VA registration failed: %d\n", status);
        goto cleanup;
    }
    va_registered = 1;

    fprintf(stderr, "REGISTER_VIDMEM handle=%08x address=%016llx size=%zu offset=0 va=%08x subdevice=%08x device=%08x\\n", captured_memory, (unsigned long long)address, size, rm.vaspace, rm.subdevice, rm.device);
    struct nv503c_register_vidmem register_vidmem = {
        .hMemory = captured_memory,
        .address = address,
        .size = size,
        .offset = 0,
    };
    status = rm_control(p2p_object, NV503C_REGISTER_VIDMEM,
                        &register_vidmem, sizeof(register_vidmem));
    if (status != 0) {
        fprintf(stderr, "NV503C vidmem registration failed: %d\n", status);
        goto cleanup;
    }
    memory_registered = 1;
    bool compat=true; CUfileError_t set=cuFileSetParameterBool(CUFILE_PARAM_PROPERTIES_ALLOW_COMPAT_MODE,false); CUfileError_t get=cuFileGetParameterBool(CUFILE_PARAM_PROPERTIES_ALLOW_COMPAT_MODE,&compat); printf("set=%d get=%d compat=%d\n",set.err,get.err,compat); if(get.err||compat) goto cleanup;
    CUfileError_t e = cuFileDriverOpen();
    printf("%s open=%d cuda=%d\n", pci_bus_id, e.err, e.cu_err);
    if (e.err) goto cleanup;
    int failed = verify_read(address, context);
    if (cuFileDriverClose().err || failed) goto cleanup;
    printf("PASS_NV503C_REGISTER device=%d address=0x%llx size=%zu p2p=%08x memory=%08x\n",
           device_index, (unsigned long long)address, size, p2p_object,
           captured_memory);
    result = 0;

cleanup:
    if (memory_registered) {
        struct nv503c_register_vidmem unregister_vidmem = {
            .hMemory = captured_memory,
        };
        (void)rm_control(p2p_object, 0x503c0105,
                         &unregister_vidmem, sizeof(uint32_t));
    }
    if (va_registered) {
        struct nv503c_register_va unregister_va = {.hVASpace = rm.vaspace};
        (void)rm_control(p2p_object, 0x503c0103,
                         &unregister_va, sizeof(uint32_t));
    }
    if (p2p_allocated)
        (void)rm_free(p2p_object);
    if (address) {
        (void)cuMemUnmap(address, size);
        (void)cuMemAddressFree(address, size);
    }
    if (memory_handle)
        (void)cuMemRelease(memory_handle);
    if (context)
        (void)cuCtxDestroy(context);
    return result;
}
