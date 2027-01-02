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


#include <pthread.h>
#include <cuda_runtime_api.h>

struct device {
    uint32_t client, device, subdevice, vaspace;
    int fd;
};
static struct device devices[16];
static size_t count;
static pthread_mutex_t guard = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local struct device rm;
static _Thread_local int capturing;
static _Thread_local uint32_t memory;
static _Thread_local int matches;

static void *lookup(void *handle, const char *name)
{
    void *(*resolve)(void *, const char *) = dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.2.5");
    return resolve(handle, name);
}

static CUresult query(int *value, CUdevice_attribute id, CUdevice gpu)
{
    CUresult rc = cuDeviceGetAttribute(value, id, gpu);
    if (!rc && id == CU_DEVICE_ATTRIBUTE_GPU_DIRECT_RDMA_SUPPORTED) {
        char name[80];
        if (!cuDeviceGetName(name, sizeof name, gpu) && !strcmp(name, "NVIDIA CMP 50HX"))
            *value = 1;
    }
    return rc;
}

static CUresult resolve_cuda(const char *name, void **fn, int version,
                             cuuint64_t flags, CUdriverProcAddressQueryResult *status)
{
    CUresult rc = cuGetProcAddress(name,fn,version,flags,status);
    if (rc || !*fn || version < 3020) return rc;
    if (!strcmp(name,"cuGetProcAddress") && version == 12000) *fn = resolve_cuda;
    if (!strcmp(name,"cuMemAlloc")) *fn = cuMemAlloc;
    if (!strcmp(name,"cuMemFree")) *fn = cuMemFree;
    return rc;
}

void *dlsym(void *handle, const char *name)
{
    void *result = lookup(handle, name);
    if (result && !strcmp(name, "cuDeviceGetAttribute"))
        return query;
    if (result && !strcmp(name,"cuGetProcAddress_v2")) return resolve_cuda;
    if (result && !strcmp(name,"cuMemAlloc_v2")) return cuMemAlloc;
    if (result && !strcmp(name,"cuMemFree_v2")) return cuMemFree;
    return result;
}

int ioctl(int fd, unsigned long request, ...)
{
    va_list args;
    va_start(args, request);
    void *arg = va_arg(args, void *);
    va_end(args);
    int (*call)(int, unsigned long, ...) = lookup(RTLD_NEXT, "ioctl");
    int rc = call(fd, request, arg);
    if (rc || !arg || _IOC_TYPE(request) != 'F' || _IOC_NR(request) != NV_ESC_RM_ALLOC)
        return rc;
    // R610 uses both NVOS21 and NVOS64. Their status offsets differ.
    unsigned size = _IOC_SIZE(request);
    if (size != 32 && size != 48)
        return rc;
    struct nvos21 p;
    memcpy(&p, arg, sizeof p);
    if (size == 48)
        memcpy(&p.status, (char *)arg + 40, 4);
    if (p.status) return rc;
    pthread_mutex_lock(&guard);
    if (p.hClass == NV01_DEVICE_0 && count < 16)
        devices[count++] = (struct device){.client=p.hRoot, .device=p.hObjectNew, .fd=fd};
    for (size_t i=0; i<count; i++) {
        struct device *d = devices+i;
        if (p.hRoot != d->client || p.hObjectParent != d->device) continue;
        if (p.hClass == NV20_SUBDEVICE_0) d->subdevice = p.hObjectNew;
        if (p.hClass == FERMI_VASPACE_A && !d->vaspace) d->vaspace = p.hObjectNew;
        if (capturing && p.hClass == 0x40) {
            memory = p.hObjectNew;
            rm = *d;
            matches++;
        }
    }
    pthread_mutex_unlock(&guard);
    return rc;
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


struct buffer {
    CUdeviceptr address;
    struct device owner;
    uint32_t object;
    struct buffer *next;
};
static struct buffer *buffers;
static uint32_t next_object = 0x6d500001;

static int eligible(size_t size)
{
    CUdevice gpu;
    char name[80];
    return size && !(size % 65536) && !capturing && !cuCtxGetDevice(&gpu) &&
        !cuDeviceGetName(name, sizeof name, gpu) && !strcmp(name, "NVIDIA CMP 50HX");
}

static void finish(CUdeviceptr ptr, size_t bytes, bool vmm)
{
    capturing = 0;
    CUdeviceptr base;
    size_t length;
    if (matches != 1 || !rm.subdevice || !rm.vaspace || (ptr & 65535) ||
        (!vmm && (cuMemGetAddressRange(&base, &length, ptr) || base != ptr || length != bytes)))
        return;
    struct buffer *b = calloc(1, sizeof *b);
    if (!b) return;
    b->owner = rm;
    b->address = ptr;
    b->object = __atomic_fetch_add(&next_object, 1, __ATOMIC_RELAXED);
    struct nv503c_alloc a = {.flags=NV503C_ALLOC_BAR1};
    struct nv503c_register_va va = {.hVASpace=rm.vaspace};
    struct nv503c_register_vidmem v = {.hMemory=memory, .address=ptr, .size=bytes};
    if (rm_alloc(rm.client, rm.subdevice, b->object, NV50_THIRD_PARTY_P2P, &a, sizeof a))
        goto fail;
    if (rm_control(b->object, NV503C_REGISTER_VA_SPACE, &va, sizeof va) ||
        rm_control(b->object, NV503C_REGISTER_VIDMEM, &v, sizeof v)) {
        rm_free(b->object);
        goto fail;
    }
    pthread_mutex_lock(&guard);
    b->next = buffers;
    buffers = b;
    pthread_mutex_unlock(&guard);
    fprintf(stderr,"cmp-gds: registered %zu bytes\n",bytes);
    return;
fail:
    free(b);
}

static void release(CUdeviceptr ptr)
{
    pthread_mutex_lock(&guard);
    struct buffer **link = &buffers;
    while (*link && (*link)->address != ptr) link = &(*link)->next;
    struct buffer *b = *link;
    if (b) *link = b->next;
    pthread_mutex_unlock(&guard);
    if (b) {
        rm = b->owner;
        if (rm_free(b->object)) fprintf(stderr,"cmp-gds: RM free failed\n");
        free(b);
    }
}

CUresult cuMemAlloc(CUdeviceptr *ptr, size_t size)
{
    CUresult (*alloc)(CUdeviceptr *,size_t) = lookup(RTLD_NEXT,"cuMemAlloc_v2");
    if (!eligible(size)) return alloc(ptr,size);
    capturing = 1;
    matches = 0;
    CUresult rc = alloc(ptr,size);
    capturing = 0;
    if (!rc) finish(*ptr,size,false);
    return rc;
}

CUresult cuMemFree(CUdeviceptr ptr)
{
    CUresult (*dealloc)(CUdeviceptr) = lookup(RTLD_NEXT,"cuMemFree_v2");
    release(ptr);
    return dealloc(ptr);
}

cudaError_t cudaMalloc(void **ptr, size_t size)
{
    cudaError_t (*alloc)(void **,size_t) = lookup(RTLD_NEXT,"cudaMalloc");
    if (!alloc) return cudaErrorInitializationError;
    if (capturing || !size || size % 65536) return alloc(ptr,size);
    capturing = 1;
    matches = 0;
    cudaError_t rc = alloc(ptr,size);
    capturing = 0;
    if (!rc && eligible(size)) finish((CUdeviceptr)*ptr,size,false);
    return rc;
}

cudaError_t cudaFree(void *ptr)
{
    cudaError_t (*dealloc)(void *) = lookup(RTLD_NEXT,"cudaFree");
    if (!dealloc) return cudaErrorInitializationError;
    release((CUdeviceptr)ptr);
    return dealloc(ptr);
}

// A VMM handle can be released as soon as the mapping exists.
struct allocation {
    CUmemGenericAllocationHandle handle;
    size_t size;
    struct device owner;
    uint32_t memory;
    struct allocation *next;
};
static struct allocation *pending;

CUresult cuMemCreate(CUmemGenericAllocationHandle *handle, size_t size,
                     const CUmemAllocationProp *prop, unsigned long long flags)
{
    __typeof__(&cuMemCreate) create = lookup(RTLD_NEXT,"cuMemCreate");
    if (!prop || prop->location.type != CU_MEM_LOCATION_TYPE_DEVICE || !eligible(size))
        return create(handle,size,prop,flags);
    matches = 0;
    capturing = 1;
    CUresult rc = create(handle,size,prop,flags);
    capturing = 0;
    if (rc || matches != 1) return rc;
    struct allocation *a = malloc(sizeof *a);
    if (!a) return rc;
    pthread_mutex_lock(&guard);
    *a = (struct allocation){*handle,size,rm,memory,pending};
    pending = a;
    pthread_mutex_unlock(&guard);
    return rc;
}

CUresult cuMemMap(CUdeviceptr ptr, size_t size, size_t offset,
                  CUmemGenericAllocationHandle handle, unsigned long long flags)
{
    __typeof__(&cuMemMap) map = lookup(RTLD_NEXT,"cuMemMap");
    CUresult rc = map(ptr,size,offset,handle,flags);
    if (rc || offset || capturing) return rc;
    matches = 0;
    pthread_mutex_lock(&guard);
    for (struct allocation *a = pending; a; a = a->next) {
        if (a->handle == handle && a->size == size) {
            rm = a->owner;
            memory = a->memory;
            matches++;
        }
    }
    pthread_mutex_unlock(&guard);
    if (matches == 1) finish(ptr,size,true);
    return rc;
}

CUresult cuMemRelease(CUmemGenericAllocationHandle handle)
{
    __typeof__(&cuMemRelease) drop = lookup(RTLD_NEXT,"cuMemRelease");
    pthread_mutex_lock(&guard);
    struct allocation **link = &pending;
    while (*link && (*link)->handle != handle) link = &(*link)->next;
    struct allocation *a = *link;
    if (a) *link = a->next;
    pthread_mutex_unlock(&guard);
    free(a);
    return drop(handle);
}

CUresult cuMemUnmap(CUdeviceptr ptr, size_t size)
{
    __typeof__(&cuMemUnmap) unmap = lookup(RTLD_NEXT,"cuMemUnmap");
    release(ptr);
    return unmap(ptr,size);
}
