/*
 * Minimal Vulkan ray-query probe/benchmark for CMP 50HX (RT fuse guard included).
 *
 * Modes:
 *   control : dispatch a plain compute shader, validate a known constant.
 *   ray     : dispatch one ray-query invocation (one hit + one miss).
 *   stress  : rounds x iterations dispatches of 256 invocations each.
 *   bench   : warmup + measured rounds of a larger dispatch package; prints
 *             per-round Mray/s and a median plus one BENCH_JSON line.
 *
 * The ray/stress/bench modes refuse to create a device or submit work unless
 * the selected GPU exposes OPT_SM_TTU_EN (BAR0+0x21168) bit 0 = 1 through
 * sysfs resource0. Run with root for resource0 access.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <vulkan/vulkan.h>

#define CHECK_VK(expr)                                                         \
    do {                                                                       \
        VkResult _r = (expr);                                                   \
        if (_r != VK_SUCCESS) {                                                 \
            fprintf(stderr, "%s:%d: Vulkan error %d in %s\n", __FILE__,        \
                    __LINE__, (int)_r, #expr);                                  \
            return 1;                                                           \
        }                                                                      \
    } while (0)

static PFN_vkCreateAccelerationStructureKHR pCreateAS;
static PFN_vkDestroyAccelerationStructureKHR pDestroyAS;
static PFN_vkGetAccelerationStructureBuildSizesKHR pGetASSizes;
static PFN_vkGetAccelerationStructureDeviceAddressKHR pGetASAddress;
static PFN_vkCmdBuildAccelerationStructuresKHR pCmdBuildAS;

typedef struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    VkDeviceSize size;
    void *mapped;
    uint64_t address;
} Buf;

typedef struct {
    VkAccelerationStructureKHR handle;
    Buf storage;
    uint64_t address;
} Accel;

static uint32_t find_memory_type(VkPhysicalDevice pd, uint32_t type_bits,
                                 VkMemoryPropertyFlags want,
                                 VkMemoryPropertyFlags fallback) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if ((type_bits & (1u << i)) &&
            (mp.memoryTypes[i].propertyFlags & want) == want) {
            return i;
        }
    }
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if ((type_bits & (1u << i)) &&
            (mp.memoryTypes[i].propertyFlags & fallback) == fallback) {
            return i;
        }
    }
    return UINT32_MAX;
}

static int create_buf(VkDevice dev, VkPhysicalDevice pd, VkDeviceSize size,
                      VkBufferUsageFlags usage, VkMemoryPropertyFlags want,
                      VkMemoryPropertyFlags fallback, int map_it, Buf *out) {
    memset(out, 0, sizeof(*out));
    out->size = size;
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    CHECK_VK(vkCreateBuffer(dev, &bi, NULL, &out->buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, out->buffer, &req);
    uint32_t mt = find_memory_type(pd, req.memoryTypeBits, want, fallback);
    if (mt == UINT32_MAX) {
        fprintf(stderr, "no memory type for buffer\n");
        return 1;
    }
    VkMemoryAllocateFlagsInfo fi = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    fi.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
        ai.pNext = &fi;
    }
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = mt;
    CHECK_VK(vkAllocateMemory(dev, &ai, NULL, &out->memory));
    CHECK_VK(vkBindBufferMemory(dev, out->buffer, out->memory, 0));
    if (map_it) {
        CHECK_VK(vkMapMemory(dev, out->memory, 0, VK_WHOLE_SIZE, 0, &out->mapped));
    }
    if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
        VkBufferDeviceAddressInfo di = {
            VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        di.buffer = out->buffer;
        out->address = vkGetBufferDeviceAddress(dev, &di);
    }
    return 0;
}

static int create_as(VkDevice dev, VkPhysicalDevice pd, VkDeviceSize size,
                     Accel *out) {
    memset(out, 0, sizeof(*out));
    if (create_buf(dev, pd, size,
                   VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &out->storage)) {
        return 1;
    }
    VkAccelerationStructureCreateInfoKHR ci = {
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    ci.buffer = out->storage.buffer;
    ci.size = size;
    ci.type = VK_ACCELERATION_STRUCTURE_TYPE_GENERIC_KHR;
    CHECK_VK(pCreateAS(dev, &ci, NULL, &out->handle));
    VkAccelerationStructureDeviceAddressInfoKHR di = {
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    di.accelerationStructure = out->handle;
    out->address = pGetASAddress(dev, &di);
    if (!out->address) {
        fprintf(stderr, "zero acceleration-structure device address\n");
        return 1;
    }
    return 0;
}

static int read_fuse_bit(const char *bdf) {
    char path[256];
    snprintf(path, sizeof(path), "/sys/bus/pci/devices/%s/resource0",
             bdf ? bdf : "0000:82:00.0");
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "cannot open %s: %s\n", path, strerror(errno));
        return -1;
    }
    volatile uint32_t *regs = mmap(NULL, 0x22000, PROT_READ, MAP_SHARED, fd, 0);
    if (regs == MAP_FAILED) {
        fprintf(stderr, "mmap %s: %s\n", path, strerror(errno));
        close(fd);
        return -1;
    }
    uint32_t v = regs[0x21168 / 4];
    munmap((void *)regs, 0x22000);
    close(fd);
    printf("OPT_SM_TTU_EN(0x21168)=0x%08x (bit0=%u)\n", v, v & 1u);
    return (int)(v & 1u);
}

static int parse_uuid16(const char *s, uint8_t out[16]) {
    if (strncmp(s, "GPU-", 4) == 0) {
        s += 4;
    }
    size_t o = 0;
    int hi = -1;
    for (; *s; s++) {
        int v;
        if (*s == '-') {
            continue;
        }
        if (*s >= '0' && *s <= '9') {
            v = *s - '0';
        } else if (*s >= 'a' && *s <= 'f') {
            v = *s - 'a' + 10;
        } else if (*s >= 'A' && *s <= 'F') {
            v = *s - 'A' + 10;
        } else {
            return -1;
        }
        if (hi < 0) {
            hi = v;
        } else {
            if (o >= 16) {
                return -1;
            }
            out[o++] = (uint8_t)((hi << 4) | v);
            hi = -1;
        }
    }
    return o == 16 ? 0 : -1;
}

static int select_device(VkInstance inst, const char *expect_pci,
                         const char *expect_uuid, VkPhysicalDevice *out_pd) {
    uint32_t count = 0;
    CHECK_VK(vkEnumeratePhysicalDevices(inst, &count, NULL));
    if (!count) {
        fprintf(stderr, "no Vulkan physical devices\n");
        return 1;
    }
    VkPhysicalDevice *pds = calloc(count, sizeof(*pds));
    CHECK_VK(vkEnumeratePhysicalDevices(inst, &count, pds));

    uint32_t want_bus = UINT32_MAX;
    if (expect_pci) {
        unsigned dom = 0, bus = 0, dev = 0, fn = 0;
        char tail = 0;
        if (sscanf(expect_pci, "%x:%x:%x.%x%c", &dom, &bus, &dev, &fn,
                   &tail) != 4) {
            fprintf(stderr, "bad --expect-pci %s\n", expect_pci);
            return 1;
        }
        if (dom != 0) {
            fprintf(stderr, "only domain 0000 supported\n");
            return 1;
        }
        want_bus = (bus << 8) | (dev << 3) | fn;
    }
    uint8_t want_uuid[16];
    int have_uuid = 0;
    if (expect_uuid) {
        if (parse_uuid16(expect_uuid, want_uuid)) {
            fprintf(stderr, "bad --expect-uuid %s\n", expect_uuid);
            return 1;
        }
        have_uuid = 1;
    }

    for (uint32_t i = 0; i < count; i++) {
        VkPhysicalDeviceIDProperties idp = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDevicePCIBusInfoPropertiesEXT pci = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT};
        VkPhysicalDeviceProperties2 props = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        props.pNext = &idp;
        idp.pNext = &pci;
        vkGetPhysicalDeviceProperties2(pds[i], &props);

        char uuid_str[33];
        for (int b = 0; b < 16; b++) {
            snprintf(uuid_str + b * 2, 3, "%02x", idp.deviceUUID[b]);
        }
        printf("device[%u] %s pci=%04x:%02x:%02x.%u uuid=%s\n", i,
               props.properties.deviceName, pci.pciDomain, pci.pciBus,
               pci.pciDevice, pci.pciFunction, uuid_str);

        if (want_bus != UINT32_MAX) {
            if (pci.pciDomain || ((pci.pciBus << 8) | (pci.pciDevice << 3) |
                                  pci.pciFunction) != want_bus) {
                continue;
            }
        }
        if (have_uuid && memcmp(want_uuid, idp.deviceUUID, 16) != 0) {
            continue;
        }
        *out_pd = pds[i];
        free(pds);
        return 0;
    }
    fprintf(stderr,
            "no Vulkan device matched the requested PCI/UUID selector\n");
    free(pds);
    return 1;
}

static int load_file(const char *path, void **data, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "open %s: %s\n", path, strerror(errno));
        return 1;
    }
    if (fseek(f, 0, SEEK_END) || ftell(f) < 0) {
        fclose(f);
        return 1;
    }
    long n = ftell(f);
    rewind(f);
    void *p = malloc((size_t)n ? (size_t)n : 1);
    if (!p || fread(p, 1, (size_t)n, f) != (size_t)n) {
        free(p);
        fclose(f);
        return 1;
    }
    fclose(f);
    *data = p;
    *size = (size_t)n;
    return 0;
}

static VkShaderModule make_module(VkDevice dev, const char *path) {
    void *data = NULL;
    size_t size = 0;
    if (load_file(path, &data, &size)) {
        return VK_NULL_HANDLE;
    }
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = size;
    ci.pCode = data;
    VkShaderModule mod = VK_NULL_HANDLE;
    VkResult r = vkCreateShaderModule(dev, &ci, NULL, &mod);
    free(data);
    if (r != VK_SUCCESS) {
        fprintf(stderr, "vkCreateShaderModule: %d\n", r);
        return VK_NULL_HANDLE;
    }
    return mod;
}

static int create_pipeline(VkDevice dev, VkPipelineLayout layout,
                           const char *shader, VkPipeline *out) {
    VkShaderModule mod = make_module(dev, shader);
    if (mod == VK_NULL_HANDLE) {
        return 1;
    }
    VkComputePipelineCreateInfo ci = {
        VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = mod;
    ci.stage.pName = "main";
    ci.layout = layout;
    VkResult r = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, out);
    vkDestroyShaderModule(dev, mod, NULL);
    if (r != VK_SUCCESS) {
        fprintf(stderr, "vkCreateComputePipelines: %d\n", r);
        return 1;
    }
    return 0;
}

static void device_uuid_string(VkPhysicalDevice pd, char out[33]) {
    VkPhysicalDeviceIDProperties idp = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 p2 = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    p2.pNext = &idp;
    vkGetPhysicalDeviceProperties2(pd, &p2);
    for (int b = 0; b < 16; b++) {
        snprintf(out + b * 2, 3, "%02x", idp.deviceUUID[b]);
    }
}

static int compare_double(const void *a, const void *b) {
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da > db) - (da < db);
}

int main(int argc, char **argv) {
    const char *mode = "control";
    const char *shader = NULL;
    const char *expect_pci = NULL;
    const char *expect_uuid = NULL;
    int iterations = 0;
    int rounds = 0;
    int groups = 0;
    int warmup = 3;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--mode") && i + 1 < argc) {
            mode = argv[++i];
        } else if (!strcmp(argv[i], "--shader") && i + 1 < argc) {
            shader = argv[++i];
        } else if (!strcmp(argv[i], "--expect-pci") && i + 1 < argc) {
            expect_pci = argv[++i];
        } else if (!strcmp(argv[i], "--expect-uuid") && i + 1 < argc) {
            expect_uuid = argv[++i];
        } else if (!strcmp(argv[i], "--iterations") && i + 1 < argc) {
            iterations = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--rounds") && i + 1 < argc) {
            rounds = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--groups") && i + 1 < argc) {
            groups = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--warmup") && i + 1 < argc) {
            warmup = atoi(argv[++i]);
        } else {
            fprintf(stderr, "unknown argument: %s\n", argv[i]);
            return 2;
        }
    }
    int is_control = !strcmp(mode, "control");
    int is_ray = !strcmp(mode, "ray");
    int is_stress = !strcmp(mode, "stress");
    int is_bench = !strcmp(mode, "bench");
    if (!is_control && !is_ray && !is_stress && !is_bench) {
        fprintf(stderr, "mode must be control, ray, stress or bench\n");
        return 2;
    }
    if (!shader) {
        shader = is_control ? "control.spv" : "rayquery.spv";
    }
    if (iterations <= 0) {
        iterations = is_bench ? 500 : 200;
    }
    if (rounds <= 0) {
        rounds = is_bench ? 5 : 3;
    }
    if (groups <= 0) {
        groups = is_bench ? 4096 : 256;
    }
    if (warmup < 0 || warmup > 100 || iterations <= 0 || rounds <= 0 ||
        groups <= 0) {
        fprintf(stderr, "invalid iterations/rounds/groups/warmup\n");
        return 2;
    }

    if (!is_control) {
        int bit = read_fuse_bit(expect_pci);
        if (bit != 1) {
            fprintf(stderr,
                    "REFUSED: OPT_SM_TTU_EN bit0 is not 1; RT work not submitted.\n");
            return 3;
        }
    }

    VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    ai.pApplicationName = "cmp50hx-rt-probe";
    ai.applicationVersion = 1;
    ai.pEngineName = "none";
    ai.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &ai;
    VkInstance inst = VK_NULL_HANDLE;
    CHECK_VK(vkCreateInstance(&ici, NULL, &inst));

    VkPhysicalDevice pd = VK_NULL_HANDLE;
    if (select_device(inst, expect_pci, expect_uuid, &pd)) {
        return 1;
    }
    char uuid_str[33];
    device_uuid_string(pd, uuid_str);

    uint32_t nprop = 0;
    vkEnumerateDeviceExtensionProperties(pd, NULL, &nprop, NULL);
    VkExtensionProperties *eprops =
        calloc(nprop ? nprop : 1, sizeof(*eprops));
    vkEnumerateDeviceExtensionProperties(pd, NULL, &nprop, eprops);
    const char *need[] = {
        VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
        VK_KHR_RAY_QUERY_EXTENSION_NAME,
        VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
        VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME,
    };
    int need_n = is_control ? 0 : 4;
    for (int n = 0; n < need_n; n++) {
        int found = 0;
        for (uint32_t i = 0; i < nprop; i++) {
            if (!strcmp(eprops[i].extensionName, need[n])) {
                found = 1;
                break;
            }
        }
        if (!found) {
            fprintf(stderr, "required device extension missing: %s\n", need[n]);
            return 1;
        }
    }
    free(eprops);

    VkPhysicalDeviceAccelerationStructureFeaturesKHR asf = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
    VkPhysicalDeviceRayQueryFeaturesKHR rqf = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    VkPhysicalDeviceVulkan12Features v12 = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    f2.pNext = &v12;
    if (!is_control) {
        v12.pNext = &asf;
        asf.pNext = &rqf;
        asf.accelerationStructure = VK_TRUE;
        rqf.rayQuery = VK_TRUE;
    }
    v12.bufferDeviceAddress = !is_control;
    vkGetPhysicalDeviceFeatures2(pd, &f2);
    if (!is_control && (!asf.accelerationStructure || !rqf.rayQuery ||
                        !v12.bufferDeviceAddress)) {
        fprintf(stderr, "required RT/bufferDeviceAddress feature not available\n");
        return 1;
    }

    uint32_t scratch_align = 256;
    if (!is_control) {
        VkPhysicalDeviceProperties2 p2 = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        VkPhysicalDeviceAccelerationStructurePropertiesKHR asp = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
        p2.pNext = &asp;
        vkGetPhysicalDeviceProperties2(pd, &p2);
        if (asp.minAccelerationStructureScratchOffsetAlignment > 0) {
            scratch_align = asp.minAccelerationStructureScratchOffsetAlignment;
        }
        printf("RT features: accelerationStructure=1 rayQuery=1 "
               "scratchAlign=%" PRIu32 "\n",
               scratch_align);
    }

    const char *dev_exts[4];
    int dev_ext_n = 0;
    if (!is_control) {
        dev_exts[dev_ext_n++] = VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME;
        dev_exts[dev_ext_n++] = VK_KHR_RAY_QUERY_EXTENSION_NAME;
        dev_exts[dev_ext_n++] = VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME;
        dev_exts[dev_ext_n++] = VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME;
    }
    VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    float prio = 1.0f;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    uint32_t qcount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &qcount, NULL);
    VkQueueFamilyProperties *qprops = calloc(qcount, sizeof(*qprops));
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &qcount, qprops);
    uint32_t qfam = UINT32_MAX;
    for (uint32_t i = 0; i < qcount; i++) {
        if (qprops[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
            qfam = i;
            break;
        }
    }
    free(qprops);
    if (qfam == UINT32_MAX) {
        fprintf(stderr, "no compute queue\n");
        return 1;
    }
    qci.queueFamilyIndex = qfam;

    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = (uint32_t)dev_ext_n;
    dci.ppEnabledExtensionNames = dev_exts;
    if (!is_control) {
        dci.pNext = &v12;
    }
    VkDevice dev = VK_NULL_HANDLE;
    CHECK_VK(vkCreateDevice(pd, &dci, NULL, &dev));
    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(dev, qfam, 0, &queue);
    if (!is_control) {
        pCreateAS = (PFN_vkCreateAccelerationStructureKHR)vkGetDeviceProcAddr(
            dev, "vkCreateAccelerationStructureKHR");
        pDestroyAS = (PFN_vkDestroyAccelerationStructureKHR)vkGetDeviceProcAddr(
            dev, "vkDestroyAccelerationStructureKHR");
        pGetASSizes =
            (PFN_vkGetAccelerationStructureBuildSizesKHR)vkGetDeviceProcAddr(
                dev, "vkGetAccelerationStructureBuildSizesKHR");
        pGetASAddress =
            (PFN_vkGetAccelerationStructureDeviceAddressKHR)vkGetDeviceProcAddr(
                dev, "vkGetAccelerationStructureDeviceAddressKHR");
        pCmdBuildAS =
            (PFN_vkCmdBuildAccelerationStructuresKHR)vkGetDeviceProcAddr(
                dev, "vkCmdBuildAccelerationStructuresKHR");
        if (!pCreateAS || !pDestroyAS || !pGetASSizes || !pGetASAddress ||
            !pCmdBuildAS) {
            fprintf(stderr, "failed to resolve acceleration-structure entry points\n");
            return 1;
        }
    }

    VkCommandPoolCreateInfo cpci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.queueFamilyIndex = qfam;
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    VkCommandPool pool = VK_NULL_HANDLE;
    CHECK_VK(vkCreateCommandPool(dev, &cpci, NULL, &pool));

    Buf outbuf;
    if (create_buf(dev, pd, 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                   1, &outbuf)) {
        return 1;
    }

    uint32_t out_groups = 1;
    if (is_stress) {
        out_groups = 256;
    } else if (is_bench) {
        out_groups = (uint32_t)groups;
    }
    int rounds_to_run = is_bench ? warmup + rounds : (is_stress ? rounds : 1);
    double *mrays = is_bench ? calloc((size_t)rounds, sizeof(double)) : NULL;
    if (is_bench && !mrays) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    int mcount = 0;

    int rc = 0;
    Accel blas = {0}, tlas = {0};
    Buf vertices = {0}, instances = {0}, scratch = {0};
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkPipelineLayout pl = VK_NULL_HANDLE;
    VkDescriptorPool dpool = VK_NULL_HANDLE;
    VkDescriptorSet dset = VK_NULL_HANDLE;
    VkPipeline pipe = VK_NULL_HANDLE;

    if (!is_control) {
        float v[9] = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
        if (create_buf(dev, pd, sizeof(v),
                       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                           VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       1, &vertices)) {
            return 1;
        }
        memcpy(vertices.mapped, v, sizeof(v));

        VkAccelerationStructureGeometryKHR g = {
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        g.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
        g.geometry.triangles.sType =
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        g.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        g.geometry.triangles.vertexData.deviceAddress = vertices.address;
        g.geometry.triangles.vertexStride = 12;
        g.geometry.triangles.maxVertex = 2;
        g.geometry.triangles.indexType = VK_INDEX_TYPE_NONE_KHR;
        VkAccelerationStructureBuildGeometryInfoKHR bgi = {
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        bgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        bgi.geometryCount = 1;
        bgi.pGeometries = &g;
        uint32_t prim_count = 1;
        VkAccelerationStructureBuildSizesInfoKHR sizes = {
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        pGetASSizes(
            dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bgi,
            &prim_count, &sizes);
        if (create_as(dev, pd, sizes.accelerationStructureSize, &blas)) {
            return 1;
        }
        if (create_buf(dev, pd, sizes.buildScratchSize + scratch_align - 1,
                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                           VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       0, &scratch)) {
            return 1;
        }

        VkAccelerationStructureInstanceKHR inst;
        memset(&inst, 0, sizeof(inst));
        inst.transform.matrix[0][0] = 1.0f;
        inst.transform.matrix[1][1] = 1.0f;
        inst.transform.matrix[2][2] = 1.0f;
        inst.mask = 0xff;
        inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        inst.accelerationStructureReference = blas.address;
        if (create_buf(dev, pd, sizeof(inst),
                       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                           VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       1, &instances)) {
            return 1;
        }
        memcpy(instances.mapped, &inst, sizeof(inst));

        VkAccelerationStructureGeometryKHR gi = {
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        gi.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        gi.geometry.instances.sType =
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        gi.geometry.instances.data.deviceAddress = instances.address;
        VkAccelerationStructureBuildGeometryInfoKHR tgi = {
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        tgi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        tgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        tgi.geometryCount = 1;
        tgi.pGeometries = &gi;
        VkAccelerationStructureBuildSizesInfoKHR tsizes = {
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        pGetASSizes(
            dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &tgi,
            &prim_count, &tsizes);
        if (create_as(dev, pd, tsizes.accelerationStructureSize, &tlas)) {
            return 1;
        }
        Buf scratch2 = {0};
        if (create_buf(dev, pd, tsizes.buildScratchSize + scratch_align - 1,
                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                           VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       0, &scratch2)) {
            return 1;
        }

        VkCommandBufferAllocateInfo cbai = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cbai.commandPool = pool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        VkCommandBuffer cb = VK_NULL_HANDLE;
        CHECK_VK(vkAllocateCommandBuffers(dev, &cbai, &cb));
        VkCommandBufferBeginInfo cbbi = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        CHECK_VK(vkBeginCommandBuffer(cb, &cbbi));

        VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;

        VkAccelerationStructureBuildRangeInfoKHR range = {
            .primitiveCount = 1};
        const VkAccelerationStructureBuildRangeInfoKHR *prange = &range;
        VkAccelerationStructureBuildGeometryInfoKHR bbuild = bgi;
        bbuild.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        bbuild.dstAccelerationStructure = blas.handle;
        bbuild.scratchData.deviceAddress =
            (scratch.address + scratch_align - 1) &
            ~(uint64_t)(scratch_align - 1);
        pCmdBuildAS(cb, 1, &bbuild, &prange);
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                             VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                             0, 1, &mb, 0, NULL, 0, NULL);

        VkAccelerationStructureBuildGeometryInfoKHR tbuild = tgi;
        tbuild.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        tbuild.dstAccelerationStructure = tlas.handle;
        tbuild.scratchData.deviceAddress =
            (scratch2.address + scratch_align - 1) &
            ~(uint64_t)(scratch_align - 1);
        pCmdBuildAS(cb, 1, &tbuild, &prange);
        CHECK_VK(vkEndCommandBuffer(cb));
        VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        CHECK_VK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
        CHECK_VK(vkQueueWaitIdle(queue));

        VkDescriptorSetLayoutBinding bind[2];
        memset(bind, 0, sizeof(bind));
        bind[0].binding = 0;
        bind[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        bind[0].descriptorCount = 1;
        bind[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        bind[1].binding = 1;
        bind[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bind[1].descriptorCount = 1;
        bind[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        VkDescriptorSetLayoutCreateInfo dlci = {
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dlci.bindingCount = 2;
        dlci.pBindings = bind;
        CHECK_VK(vkCreateDescriptorSetLayout(dev, &dlci, NULL, &dsl));
        VkPipelineLayoutCreateInfo plci = {
            VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &dsl;
        CHECK_VK(vkCreatePipelineLayout(dev, &plci, NULL, &pl));

        VkDescriptorPoolSize ps[2];
        ps[0].type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        ps[0].descriptorCount = 1;
        ps[1].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        ps[1].descriptorCount = 1;
        VkDescriptorPoolCreateInfo dpci = {
            VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpci.maxSets = 1;
        dpci.poolSizeCount = 2;
        dpci.pPoolSizes = ps;
        CHECK_VK(vkCreateDescriptorPool(dev, &dpci, NULL, &dpool));
        VkDescriptorSetAllocateInfo dsai = {
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsai.descriptorPool = dpool;
        dsai.descriptorSetCount = 1;
        dsai.pSetLayouts = &dsl;
        CHECK_VK(vkAllocateDescriptorSets(dev, &dsai, &dset));

        VkWriteDescriptorSetAccelerationStructureKHR was = {
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        was.accelerationStructureCount = 1;
        was.pAccelerationStructures = &tlas.handle;
        VkDescriptorBufferInfo dbi = {outbuf.buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet writes[2];
        memset(writes, 0, sizeof(writes));
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].pNext = &was;
        writes[0].dstSet = dset;
        writes[0].dstBinding = 0;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType =
            VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = dset;
        writes[1].dstBinding = 1;
        writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[1].pBufferInfo = &dbi;
        vkUpdateDescriptorSets(dev, 2, writes, 0, NULL);
        vkDestroyCommandPool(dev, pool, NULL);
        pool = VK_NULL_HANDLE;
        if (create_pipeline(dev, pl, shader, &pipe)) {
            return 1;
        }
        (void)scratch2;
    } else {
        VkDescriptorSetLayoutBinding bind[1];
        memset(bind, 0, sizeof(bind));
        bind[0].binding = 0;
        bind[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bind[0].descriptorCount = 1;
        bind[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        VkDescriptorSetLayoutCreateInfo dlci = {
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dlci.bindingCount = 1;
        dlci.pBindings = bind;
        CHECK_VK(vkCreateDescriptorSetLayout(dev, &dlci, NULL, &dsl));
        VkPipelineLayoutCreateInfo plci = {
            VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &dsl;
        CHECK_VK(vkCreatePipelineLayout(dev, &plci, NULL, &pl));

        VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
        VkDescriptorPoolCreateInfo dpci = {
            VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpci.maxSets = 1;
        dpci.poolSizeCount = 1;
        dpci.pPoolSizes = &ps;
        CHECK_VK(vkCreateDescriptorPool(dev, &dpci, NULL, &dpool));
        VkDescriptorSetAllocateInfo dsai = {
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsai.descriptorPool = dpool;
        dsai.descriptorSetCount = 1;
        dsai.pSetLayouts = &dsl;
        CHECK_VK(vkAllocateDescriptorSets(dev, &dsai, &dset));
        VkDescriptorBufferInfo dbi = {outbuf.buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = dset;
        w.dstBinding = 0;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &dbi;
        vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
        if (create_pipeline(dev, pl, shader, &pipe)) {
            return 1;
        }
    }

    VkCommandPool pool_cmd = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo cpci2 = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci2.queueFamilyIndex = qfam;
    cpci2.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    CHECK_VK(vkCreateCommandPool(dev, &cpci2, NULL, &pool_cmd));
    VkCommandBufferAllocateInfo cbai = {
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = pool_cmd;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    CHECK_VK(vkAllocateCommandBuffers(dev, &cbai, &cb));

    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence = VK_NULL_HANDLE;
    CHECK_VK(vkCreateFence(dev, &fci, NULL, &fence));

    uint32_t *result = (uint32_t *)outbuf.mapped;
    for (int round = 0; round < rounds_to_run; round++) {
        VkCommandBufferBeginInfo bi = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        CHECK_VK(vkBeginCommandBuffer(cb, &bi));
        vkCmdFillBuffer(cb, outbuf.buffer, 0, VK_WHOLE_SIZE, 0);
        VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT |
                           VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb,
                             0, NULL, 0, NULL);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1,
                                &dset, 0, NULL);
        int dispatches = (is_ray || is_stress || is_bench) ? iterations : 1;
        for (int i = 0; i < dispatches; i++) {
            vkCmdDispatch(cb, out_groups, 1, 1);
        }
        CHECK_VK(vkEndCommandBuffer(cb));
        VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        CHECK_VK(vkResetFences(dev, 1, &fence));
        struct timespec ts0, ts1;
        clock_gettime(CLOCK_MONOTONIC, &ts0);
        CHECK_VK(vkQueueSubmit(queue, 1, &si, fence));
        CHECK_VK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 30000000000ULL));
        clock_gettime(CLOCK_MONOTONIC, &ts1);

        uint32_t expected = 1;
        if (is_control) {
            if (result[0] != 0x12345678u || result[1] != 0xcafebabeu ||
                result[2] != 0u || result[3] != 0x55aa55aau) {
                fprintf(stderr, "CONTROL FAIL: %08x %08x %08x %08x\n",
                        result[0], result[1], result[2], result[3]);
                rc = 1;
            } else {
                printf("control: PASS values=%08x/%08x/%08x/%08x\n",
                       result[0], result[1], result[2], result[3]);
            }
            break;
        }
        expected = (is_bench ? (uint32_t)groups
                             : (is_stress ? 256u : 1u)) *
                   (uint32_t)iterations;
        if (result[0] == expected && result[1] == expected &&
            result[2] == 0u) {
            if (is_bench) {
                if (round < warmup) {
                    printf("bench warmup=%d: PASS hits=%u misses=%u errors=%u\n",
                           round + 1, result[0], result[1], result[2]);
                } else {
                    double ms = (double)(ts1.tv_sec - ts0.tv_sec) * 1000.0 +
                                (double)(ts1.tv_nsec - ts0.tv_nsec) / 1e6;
                    double rays = (double)expected * 2.0;
                    double rate = (ms > 0.0) ? rays / (ms * 1000.0) : 0.0;
                    mrays[mcount++] = rate;
                    printf("bench round=%d: PASS hits=%u misses=%u errors=%u "
                           "rays=%" PRIu64 " elapsed_ms=%.3f mrays_per_s=%.3f\n",
                           round - warmup + 1, result[0], result[1], result[2],
                           (uint64_t)expected * 2u, ms, rate);
                }
            } else {
                printf("%s round=%d: PASS hits=%u misses=%u errors=%u "
                       "expected_each=%u\n",
                       mode, round + 1, result[0], result[1], result[2], expected);
            }
        } else {
            fprintf(stderr,
                    "%s round=%d: FAIL hits=%u misses=%u errors=%u "
                    "expected_each=%u\n",
                    mode, round + 1, result[0], result[1], result[2], expected);
            rc = 1;
            break;
        }
    }
    if (is_bench && rc == 0 && mcount == rounds) {
        qsort(mrays, (size_t)mcount, sizeof(double), compare_double);
        double median = (mcount % 2 == 0)
                            ? (mrays[mcount / 2 - 1] + mrays[mcount / 2]) / 2.0
                            : mrays[mcount / 2];
        uint64_t per_round = (uint64_t)out_groups * (uint64_t)iterations * 2u;
        uint64_t total = per_round * (uint64_t)rounds;
        printf("BENCH_JSON {\"mode\":\"bench\",\"pci\":\"%s\",\"uuid\":\"%s\","
               "\"groups\":%u,\"iterations\":%d,\"warmup\":%d,\"rounds\":%d,"
               "\"rays_per_round\":%" PRIu64 ",\"ray_queries_total\":%" PRIu64
               ",\"mrays_per_s\":[",
               expect_pci ? expect_pci : "", uuid_str, out_groups, iterations,
               warmup, rounds, per_round, total);
        for (int i = 0; i < mcount; i++) {
            printf("%s%.3f", i ? "," : "", mrays[i]);
        }
        printf("],\"median_mrays_per_s\":%.3f,\"errors\":0}\n", median);
    }

    vkDeviceWaitIdle(dev);
    free(mrays);
    if (pipe) vkDestroyPipeline(dev, pipe, NULL);
    if (pl) vkDestroyPipelineLayout(dev, pl, NULL);
    if (dsl) vkDestroyDescriptorSetLayout(dev, dsl, NULL);
    if (dpool) vkDestroyDescriptorPool(dev, dpool, NULL);
    if (fence) vkDestroyFence(dev, fence, NULL);
    if (pool_cmd) vkDestroyCommandPool(dev, pool_cmd, NULL);
    if (pool) vkDestroyCommandPool(dev, pool, NULL);
    if (blas.handle) pDestroyAS(dev, blas.handle, NULL);
    if (tlas.handle) pDestroyAS(dev, tlas.handle, NULL);
    Buf *bufs[] = {&outbuf, &vertices, &instances, &scratch,
                   &blas.storage, &tlas.storage};
    for (size_t i = 0; i < sizeof(bufs) / sizeof(bufs[0]); i++) {
        if (bufs[i]->mapped) vkUnmapMemory(dev, bufs[i]->memory);
        if (bufs[i]->buffer) vkDestroyBuffer(dev, bufs[i]->buffer, NULL);
        if (bufs[i]->memory) vkFreeMemory(dev, bufs[i]->memory, NULL);
    }
    vkDestroyDevice(dev, NULL);
    vkDestroyInstance(inst, NULL);
    return rc;
}
