// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal Linux legacy-RM ioctl helper for CMP 50HX PCIe speed training.
 *
 * Uses /dev/nvidiactl and NV_ESC_RM_ALLOC / NV_ESC_RM_CONTROL (RM command
 * NV2080_CTRL_CMD_BUS_SET_PCIE_SPEED, 0x20801805).  The RM ioctl structures
 * are defined here so the helper has no NVIDIA SDK build dependency.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define NV_IOCTL_MAGIC              'F'
#define NV_ESC_RM_FREE              0x29
#define NV_ESC_RM_CONTROL           0x2a
#define NV_ESC_RM_ALLOC             0x2b

#define NV01_ROOT_CLIENT            0x41
#define NV01_DEVICE_0               0x80
#define NV20_SUBDEVICE_0            0x2080

#define CMD_GET_ATTACHED_IDS        0x201
#define CMD_GET_ID_INFO             0x202
#define CMD_GPU_ATTACH_IDS          0x215
#define CMD_GET_PCI_INFO            0x21b
#define CMD_BUS_SET_PCIE_SPEED      0x20801805
#define CMD_BUS_GET_INFO_V2         0x20801823

#define ATTACH_ALL_PROBED_IDS       0x0000ffffU
#define INVALID_GPU_ID              0xffffffffU
#define MAX_GPUS                    32

#define RM_OK                       0x0

struct nvos21 {
    uint32_t hRoot;
    uint32_t hObjectParent;
    uint32_t hObjectNew;
    int32_t  hClass;
    uint64_t pAllocParms;
    uint32_t paramsSize;
    int32_t  status;
};

struct nvos54 {
    uint32_t hClient;
    uint32_t hObject;
    uint32_t cmd;
    uint32_t flags;
    uint64_t params;
    uint32_t paramsSize;
    int32_t  status;
};

struct nvos00 {
    uint32_t hRoot;
    uint32_t hObjectParent;
    uint32_t hObjectOld;
    int32_t  status;
};

_Static_assert(sizeof(struct nvos21) == 32, "NVOS21 size");
_Static_assert(sizeof(struct nvos54) == 32, "NVOS54 size");
_Static_assert(sizeof(struct nvos00) == 16, "NVOS00 size");

#define IOCTL_RM_ALLOC   _IOWR(NV_IOCTL_MAGIC, NV_ESC_RM_ALLOC, struct nvos21)
#define IOCTL_RM_CONTROL _IOWR(NV_IOCTL_MAGIC, NV_ESC_RM_CONTROL, struct nvos54)
#define IOCTL_RM_FREE    _IOWR(NV_IOCTL_MAGIC, NV_ESC_RM_FREE, struct nvos00)

static void put32(void *p, uint32_t v)
{
    memcpy(p, &v, sizeof(v));
}

static uint32_t get32(const void *p)
{
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static uint16_t get16(const void *p)
{
    uint16_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static int rm_alloc(int fd, uint32_t hRoot, uint32_t hParent,
                    uint32_t *hNew, uint32_t hClass,
                    void *params, uint32_t paramsSize)
{
    struct nvos21 io;
    memset(&io, 0, sizeof(io));
    io.hRoot = hRoot;
    io.hObjectParent = hParent;
    io.hObjectNew = 0;
    io.hClass = (int32_t)hClass;
    io.pAllocParms = (params != NULL) ? (uint64_t)(uintptr_t)params : 0;
    io.paramsSize = paramsSize;
    if (ioctl(fd, IOCTL_RM_ALLOC, &io) < 0) {
        fprintf(stderr, "RM_ALLOC class 0x%x ioctl: %s\n",
                hClass, strerror(errno));
        return -1;
    }
    if (io.status != RM_OK) {
        fprintf(stderr, "RM_ALLOC class 0x%x status=0x%x\n",
                hClass, (uint32_t)io.status);
        return -1;
    }
    *hNew = io.hObjectNew;
    return 0;
}

static int rm_free(int fd, uint32_t hRoot, uint32_t hParent, uint32_t hObject)
{
    struct nvos00 io;
    memset(&io, 0, sizeof(io));
    io.hRoot = hRoot;
    io.hObjectParent = hParent;
    io.hObjectOld = hObject;
    if (ioctl(fd, IOCTL_RM_FREE, &io) < 0) {
        fprintf(stderr, "RM_FREE 0x%x ioctl: %s\n",
                hObject, strerror(errno));
        return -1;
    }
    if (io.status != RM_OK) {
        fprintf(stderr, "RM_FREE 0x%x status=0x%x\n",
                hObject, (uint32_t)io.status);
        return -1;
    }
    return 0;
}

static int rm_control(int fd, uint32_t hClient, uint32_t hObject,
                      uint32_t cmd, void *params, uint32_t paramsSize)
{
    struct nvos54 io;
    memset(&io, 0, sizeof(io));
    io.hClient = hClient;
    io.hObject = hObject;
    io.cmd = cmd;
    io.flags = 0;
    io.params = (uint64_t)(uintptr_t)params;
    io.paramsSize = paramsSize;
    if (ioctl(fd, IOCTL_RM_CONTROL, &io) < 0) {
        fprintf(stderr, "RM_CONTROL 0x%x ioctl: %s\n",
                cmd, strerror(errno));
        return -1;
    }
    return io.status;
}

static int get_attached_ids(int fd, uint32_t hClient, uint32_t *ids)
{
    uint32_t buf[MAX_GPUS];
    int st;
    size_t i;

    memset(buf, 0xff, sizeof(buf));
    st = rm_control(fd, hClient, hClient, CMD_GET_ATTACHED_IDS,
                    buf, sizeof(buf));
    if (st != RM_OK) {
        fprintf(stderr, "GPU_GET_ATTACHED_IDS status=0x%x\n", (uint32_t)st);
        return -1;
    }
    for (i = 0; i < MAX_GPUS; i++)
        ids[i] = buf[i];
    return 0;
}

static int attach_all_gpus(int fd, uint32_t hClient)
{
    uint32_t buf[MAX_GPUS + 1];
    size_t i;
    int st;

    for (i = 0; i < MAX_GPUS; i++)
        buf[i] = INVALID_GPU_ID;
    buf[0] = ATTACH_ALL_PROBED_IDS;
    buf[MAX_GPUS] = 0;
    st = rm_control(fd, hClient, hClient, CMD_GPU_ATTACH_IDS,
                    buf, sizeof(buf));
    if (st != RM_OK) {
        fprintf(stderr, "GPU_ATTACH_IDS status=0x%x failedId=0x%x\n",
                (uint32_t)st, buf[MAX_GPUS]);
        return -1;
    }
    return 0;
}

static void print_link(const char *bdf)
{
    char path[256];
    char line[64];
    FILE *f;

    snprintf(path, sizeof(path), "/sys/bus/pci/devices/%s/current_link_speed", bdf);
    f = fopen(path, "r");
    if (f == NULL) {
        printf("  link %s: unavailable (%s)\n", bdf, strerror(errno));
        return;
    }
    if (fgets(line, sizeof(line), f) != NULL)
        printf("  link %s: %s", bdf, line);
    fclose(f);
}

static int link_speed_gen(const char *bdf)
{
    char path[256];
    char line[64];
    FILE *f;

    snprintf(path, sizeof(path), "/sys/bus/pci/devices/%s/current_link_speed", bdf);
    f = fopen(path, "r");
    if (f == NULL)
        return 0;
    if (fgets(line, sizeof(line), f) == NULL) {
        fclose(f);
        return 0;
    }
    fclose(f);
    if (strstr(line, "8.0") != NULL)
        return 3;
    if (strstr(line, "5.0") != NULL)
        return 2;
    if (strstr(line, "2.5") != NULL)
        return 1;
    return 0;
}

static int get_device_minor(const char *bdf, uint32_t *minor)
{
    char path[256];
    char line[128];
    FILE *f;
    unsigned value;

    /* RM deviceInstance can differ from the Linux /dev/nvidia minor. */
    snprintf(path, sizeof(path),
             "/proc/driver/nvidia/gpus/%s/information", bdf);
    f = fopen(path, "r");
    if (f == NULL)
        return -1;
    while (fgets(line, sizeof(line), f) != NULL) {
        if (sscanf(line, "Device Minor: %u", &value) == 1) {
            fclose(f);
            *minor = value;
            return 0;
        }
    }
    fclose(f);
    return -1;
}

static int print_rm_link(int fd, uint32_t hClient, uint32_t hSub)
{
    uint32_t buf[1 + 0x34 * 2];
    uint32_t caps, status, gen;
    int st;

    memset(buf, 0, sizeof(buf));
    buf[0] = 3;
    buf[1] = 3;      /* PCIE_GPU_LINK_CAPS */
    buf[3] = 7;      /* PCIE_GPU_LINK_CTRL_STATUS */
    buf[5] = 0x2d;   /* PCIE_GEN_INFO */
    st = rm_control(fd, hClient, hSub, CMD_BUS_GET_INFO_V2,
                    buf, sizeof(buf));
    if (st != RM_OK) {
        printf("  BUS_GET_INFO_V2 status=0x%x\n", (uint32_t)st);
        return st;
    }
    caps = buf[2];
    status = buf[4];
    gen = buf[6];
    printf("  RM link: cur=Gen%u x%u max=Gen%u capGen=%u "
           "currGen=%u gpuGen=%u speedChangesDisabled=%u\n",
           (status >> 16) & 0xfU, (status >> 20) & 0x3fU,
           caps & 0xfU, ((gen >> 12) & 0xfU) + 1U,
           ((gen >> 16) & 0xfU) + 1U, ((gen >> 20) & 0xfU) + 1U,
           (gen >> 24) & 1U);
    return 0;
}

static int parse_bdf(const char *s, unsigned int *domain,
                     unsigned int *bus, unsigned int *slot)
{
    unsigned int fn = 0;
    if (sscanf(s, "%x:%x:%x.%x", domain, bus, slot, &fn) == 4)
        return 0;
    if (sscanf(s, "%x:%x.%x", bus, slot, &fn) == 3) {
        *domain = 0;
        return 0;
    }
    return -1;
}

int main(int argc, char **argv)
{
    const char *select_bdf = NULL;
    const char *speed_arg = NULL;
    int info_only = 0;
    uint32_t speeds[8];
    size_t speed_count = 0;
    int fd;
    uint32_t hClient = 0;
    uint32_t ids[MAX_GPUS];
    unsigned int want_domain = 0, want_bus = 0, want_slot = 0;
    int have_select = 0;
    size_t i;
    int found = 0;
    int all_speed_ok = 1;
    int rc = 1;

    for (int a = 1; a < argc; a++) {
        if (strcmp(argv[a], "--bdf") == 0 && a + 1 < argc) {
            select_bdf = argv[++a];
        } else if (strcmp(argv[a], "--speed") == 0 && a + 1 < argc) {
            speed_arg = argv[++a];
        } else if (strcmp(argv[a], "--info") == 0) {
            info_only = 1;
        } else {
            fprintf(stderr,
                    "usage: %s [--bdf DDDD:BB:SS.F] [--speed 1..3] [--info]\n",
                    argv[0]);
            return 2;
        }
    }
    if (select_bdf != NULL) {
        if (parse_bdf(select_bdf, &want_domain, &want_bus, &want_slot) != 0) {
            fprintf(stderr, "invalid BDF: %s\n", select_bdf);
            return 2;
        }
        have_select = 1;
    }
    if (speed_arg != NULL) {
        char *copy = strdup(speed_arg);
        char *save = NULL;
        char *tok;
        if (copy == NULL)
            return 2;
        for (tok = strtok_r(copy, ",", &save); tok != NULL;
             tok = strtok_r(NULL, ",", &save)) {
            char *end = NULL;
            unsigned long value;
            if (speed_count >= sizeof(speeds) / sizeof(speeds[0])) {
                fprintf(stderr, "too many speeds\n");
                free(copy);
                return 2;
            }
            errno = 0;
            value = strtoul(tok, &end, 0);
            if (errno != 0 || end == tok || *end != '\0' ||
                value < 1UL || value > 3UL) {
                fprintf(stderr, "invalid speed '%s' (expected 1..3)\n", tok);
                free(copy);
                return 2;
            }
            speeds[speed_count++] = (uint32_t)value;
        }
        free(copy);
        if (speed_count == 0)
            speed_arg = NULL;
    }

    fd = open("/dev/nvidiactl", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "open /dev/nvidiactl: %s\n", strerror(errno));
        return 1;
    }

    if (rm_alloc(fd, 0, 0, &hClient, NV01_ROOT_CLIENT, NULL, 0) != 0)
        goto out;
    printf("hClient=0x%x\n", hClient);

    memset(ids, 0xff, sizeof(ids));
    if (get_attached_ids(fd, hClient, ids) != 0)
        goto out_client;
    if (ids[0] == INVALID_GPU_ID || ids[0] == 0) {
        printf("no attached GPUs; attaching all probed IDs\n");
        if (attach_all_gpus(fd, hClient) != 0)
            goto out_client;
        memset(ids, 0xff, sizeof(ids));
        if (get_attached_ids(fd, hClient, ids) != 0)
            goto out_client;
    }

    for (i = 0; i < MAX_GPUS; i++) {
        uint32_t id = ids[i];
        uint32_t idinfo[10];
        uint32_t pciinfo[3];
        uint32_t dev_inst, sub_inst, dev_minor, domain, bus, slot;
        char bdf[32];
        uint32_t hDev = 0, hSub = 0;
        uint32_t devparams[14];
        uint32_t subparams[1];
        char devpath[64];
        int devfd = -1;
        int st;

        if (id == INVALID_GPU_ID || id == 0)
            break;
        memset(idinfo, 0, sizeof(idinfo));
        put32(idinfo, id);
        st = rm_control(fd, hClient, hClient, CMD_GET_ID_INFO,
                        idinfo, sizeof(idinfo));
        if (st != RM_OK) {
            fprintf(stderr, "GPU 0x%x GET_ID_INFO status=0x%x\n",
                    id, (uint32_t)st);
            continue;
        }
        dev_inst = get32(&idinfo[2]);
        sub_inst = get32(&idinfo[3]);

        memset(pciinfo, 0, sizeof(pciinfo));
        put32(pciinfo, id);
        st = rm_control(fd, hClient, hClient, CMD_GET_PCI_INFO,
                        pciinfo, sizeof(pciinfo));
        if (st != RM_OK) {
            fprintf(stderr, "GPU 0x%x GET_PCI_INFO status=0x%x\n",
                    id, (uint32_t)st);
            continue;
        }
        domain = get32(&pciinfo[1]);
        bus = get16(&pciinfo[2]);
        slot = get16(((const uint8_t *)pciinfo) + 10);
        snprintf(bdf, sizeof(bdf), "%04x:%02x:%02x.0",
                 domain, bus, slot);
        if (get_device_minor(bdf, &dev_minor) != 0) {
            fprintf(stderr, "GPU 0x%x BDF %s has no NVIDIA device minor\n",
                    id, bdf);
            continue;
        }

        if (have_select &&
            (domain != want_domain || bus != want_bus ||
             slot != want_slot))
            continue;

        found = 1;
        printf("GPU id=0x%x bdf=%s devInst=%u subInst=%u minor=%u\n",
               id, bdf, dev_inst, sub_inst, dev_minor);
        snprintf(devpath, sizeof(devpath), "/dev/nvidia%u", dev_minor);
        devfd = open(devpath, O_RDWR | O_CLOEXEC);
        if (devfd < 0) {
            fprintf(stderr, "  open %s: %s\n", devpath, strerror(errno));
            all_speed_ok = 0;
            continue;
        }
        printf("  opened %s\n", devpath);
        memset(devparams, 0, sizeof(devparams));
        put32(&devparams[0], dev_inst);
        put32(&devparams[1], hClient);
        if (rm_alloc(fd, hClient, hClient, &hDev, NV01_DEVICE_0,
                     devparams, sizeof(devparams)) != 0) {
            all_speed_ok = 0;
            close(devfd);
            continue;
        }
        memset(subparams, 0, sizeof(subparams));
        put32(&subparams[0], sub_inst);
        if (rm_alloc(fd, hClient, hDev, &hSub, NV20_SUBDEVICE_0,
                     subparams, sizeof(subparams)) != 0) {
            all_speed_ok = 0;
            rm_free(fd, hClient, hClient, hDev);
            close(devfd);
            continue;
        }
        printf("  hDev=0x%x hSub=0x%x\n", hDev, hSub);
        (void)print_rm_link(fd, hClient, hSub);
        if (speed_arg != NULL && !info_only) {
            size_t si;
            int speed_fail = 0;
            for (si = 0; si < speed_count; si++) {
                uint32_t speed = speeds[si];
                printf("  SET_PCIE_SPEED(%u)...\n", speed);
                st = rm_control(fd, hClient, hSub,
                                CMD_BUS_SET_PCIE_SPEED,
                                &speed, sizeof(speed));
                if (st < 0) {
                    fprintf(stderr, "  SET_PCIE_SPEED ioctl failed\n");
                    speed_fail = 1;
                    break;
                }
                printf("  SET_PCIE_SPEED(%u) status=0x%x\n",
                       speed, (uint32_t)st);
                if (st != RM_OK)
                    speed_fail = 1;
                usleep(300000);
                print_link(bdf);
                (void)print_rm_link(fd, hClient, hSub);
            }
            {
                uint32_t last = speeds[speed_count - 1];
                int gen = link_speed_gen(bdf);

                printf("  verify: link_gen=%d target=%u %s\n",
                       gen, last,
                       (!speed_fail && gen >= (int)last) ? "OK" : "FAIL");
                if (speed_fail || gen < (int)last)
                    all_speed_ok = 0;
            }
        }
        rm_free(fd, hClient, hDev, hSub);
        rm_free(fd, hClient, hClient, hDev);
        close(devfd);
        if (!info_only && speed_arg != NULL && have_select)
            break;
    }
    if (!found) {
        fprintf(stderr, "requested GPU not found\n");
        rc = 1;
    } else if (info_only || speed_arg == NULL) {
        rc = 0;
    } else {
        rc = all_speed_ok ? 0 : 1;
    }

out_client:
    rm_free(fd, hClient, 0, hClient);
out:
    close(fd);
    return rc;
}
