/*
 * 50HX codec + RT/TTU fuse-shadow stage (second stage, runs after NVUU).
 *
 * NVUU (all-gates payload) performs Row-0/1 re-sense, opens the fuse gates and
 * leaves EN_SW_OVERRIDE=1 on every CMP 50HX.  This application clears the
 * OPT_NVDEC_DISABLE / OPT_NVENC_DISABLE shadow bits and then, only after the
 * codec guard/readback succeeds on the same card, enables OPT_SM_TTU_EN
 * (BAR0+0x21168, bit 0) = 1.  Both writes are fail-closed, verified by exact
 * readback and rolled back on mismatch.
 *
 * No OTP burn, no FUSE_WDATA write, no CMD_WRITE, no PCI config writes unless
 * Memory Space decode is off.  The modifications are volatile and disappear
 * on power cycle (and are re-applied on every boot through NVUU's
 * chain_target).
 */
#include <efi.h>
#include <efilib.h>
#include <efipciio.h>
#include <efiprot.h>
#include <efifs.h>
#include <efidevp.h>
#include <stdarg.h>
#include "rt_shadow_logic.h"

#define CODEC_LOG_PATH L"\\50hx_codec_log.txt"
#define RT_LOG_PATH L"\\50hx_rt_log.txt"

/* ---------- log to ESP -------------------------------------------------- */
static EFI_HANDLE g_IH;
static CHAR16 log_line[512];
static EFI_GUID li_guid = {0x5B1B31A1,0x9562,0x11D2,{0x8E,0x3F,0x00,0xA0,0xC9,0x69,0x72,0x3B}};
static EFI_GUID fs_guid = {0x0964E5B22,0x6459,0x11D2,{0x8E,0x39,0x00,0xA0,0xC9,0x69,0x72,0x3B}};

static void log_append(const CHAR16 *path, const CHAR16 *line, BOOLEAN console)
{
    EFI_LOADED_IMAGE *li = NULL;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = NULL;
    EFI_FILE_PROTOCOL *root = NULL, *f = NULL;
    EFI_STATUS st;
    UINTN len = 0;
    char buf[512];

    while (line[len] && len < 500) len++;
    if (!len) return;
    for (UINTN i = 0; i < len && i + 1 < sizeof(buf); i++)
        buf[i] = (char)line[i];
    buf[len] = 0;

    if (console && ST && ST->ConOut)
        uefi_call_wrapper(ST->ConOut->OutputString, 2, ST->ConOut,
                          (CHAR16 *)line);

    if (!BS || !g_IH) return;
    if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, g_IH,
                                    &li_guid, (void **)&li)) || !li ||
        !li->DeviceHandle)
        return;
    if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, li->DeviceHandle,
                                    &fs_guid, (void **)&fs)) || !fs)
        return;
    if (EFI_ERROR(uefi_call_wrapper(fs->OpenVolume, 2, fs, &root)) || !root)
        return;
    st = uefi_call_wrapper(root->Open, 5, root, &f, (CHAR16 *)path,
                           EFI_FILE_MODE_CREATE | EFI_FILE_MODE_READ |
                           EFI_FILE_MODE_WRITE, 0);
    if (!EFI_ERROR(st) && f) {
        uefi_call_wrapper(f->SetPosition, 2, f, 0xFFFFFFFFFFFFFFFFULL);
        uefi_call_wrapper(f->Write, 3, f, &len, buf);
        uefi_call_wrapper(f->Flush, 1, f);
        uefi_call_wrapper(f->Close, 1, f);
    }
    uefi_call_wrapper(root->Close, 1, root);
}

static void log_clear_path(const CHAR16 *path)
{
    EFI_LOADED_IMAGE *li = NULL;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = NULL;
    EFI_FILE_PROTOCOL *root = NULL, *f = NULL;
    EFI_STATUS st;

    if (!BS || !g_IH) return;
    if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, g_IH,
                                    &li_guid, (void **)&li)) || !li ||
        !li->DeviceHandle)
        return;
    if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, li->DeviceHandle,
                                    &fs_guid, (void **)&fs)) || !fs)
        return;
    if (EFI_ERROR(uefi_call_wrapper(fs->OpenVolume, 2, fs, &root)) || !root)
        return;
    st = uefi_call_wrapper(root->Open, 5, root, &f, (CHAR16 *)path,
                           EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0);
    if (!EFI_ERROR(st) && f) {
        uefi_call_wrapper(f->Delete, 1, f);
    }
    uefi_call_wrapper(root->Close, 1, root);
}

static void vformat_line(const CHAR16 *fmt, va_list ap)
{
    UINTN w = 0;

    while (*fmt && w < 480) {
        if (*fmt == L'\n') {
            log_line[w++] = L'\r';
            if (w < 480) log_line[w++] = L'\n';
            fmt++;
            continue;
        }
        if (*fmt != L'%') { log_line[w++] = *fmt++; continue; }
        fmt++;
        if (*fmt == L'%') { log_line[w++] = L'%'; fmt++; continue; }
        int zero = 0, width = 0, is64 = 0;
        while (*fmt == L'0' || (*fmt >= L'1' && *fmt <= L'9')) {
            if (*fmt == L'0') zero = 1;
            else width = width * 10 + (*fmt - L'0');
            fmt++;
        }
        while (*fmt == L'l') { is64 = 1; fmt++; }
        if (*fmt == L'x' || *fmt == L'X') {
            unsigned long long v = is64 ? va_arg(ap, unsigned long long)
                                        : (unsigned)va_arg(ap, unsigned int);
            CHAR16 tmp[24]; int i = 0;
            do { int d = (int)(v & 0xF); tmp[i++] = d < 10 ? L'0'+d : L'a'+d-10; v >>= 4; } while (v);
            while (i < (zero ? width : 0)) tmp[i++] = L'0';
            while (i > 0 && w < 480) log_line[w++] = tmp[--i];
            fmt++;
        } else if (*fmt == L'u' || *fmt == L'd') {
            unsigned long long v = is64 ? va_arg(ap, unsigned long long)
                                        : (unsigned)va_arg(ap, unsigned int);
            CHAR16 tmp[24]; int i = 0;
            do { tmp[i++] = L'0' + (v % 10); v /= 10; } while (v);
            while (i > 0 && w < 480) log_line[w++] = tmp[--i];
            fmt++;
        } else if (*fmt == L's') {
            const CHAR16 *s = va_arg(ap, const CHAR16 *);
            if (!s) s = L"(null)";
            while (*s && w < 480) log_line[w++] = *s++;
            fmt++;
        } else if (*fmt == L'r') {
            unsigned long long v = va_arg(ap, unsigned long long);
            CHAR16 tmp[24]; int i = 0;
            do { int d = (int)(v & 0xF); tmp[i++] = d < 10 ? L'0'+d : L'a'+d-10; v >>= 4; } while (v);
            while (i > 0 && w < 480) log_line[w++] = tmp[--i];
            fmt++;
        } else {
            log_line[w++] = *fmt ? *fmt : L'?';
            if (*fmt) fmt++;
        }
    }
    log_line[w] = 0;
}

static void kprint(const CHAR16 *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vformat_line(fmt, ap);
    va_end(ap);
    log_append(CODEC_LOG_PATH, log_line, TRUE);
}

static void rprint(const CHAR16 *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vformat_line(fmt, ap);
    va_end(ap);
    log_append(RT_LOG_PATH, log_line, FALSE);
}

/* ---------- PCI config via CF8/CFC ------------------------------------- */
static UINT32 cfg_read32(UINTN bus, UINTN dev, UINTN fn, UINTN reg)
{
    UINT32 addr = 0x80000000u | ((UINT32)bus << 16) |
                  ((UINT32)(dev & 0x1F) << 11) |
                  ((UINT32)(fn & 7) << 8) | ((UINT32)reg & 0xFC);
    UINT32 val;
    __asm__ __volatile__("outl %0, %w1" : : "a"(addr), "Nd"(0xCF8));
    __asm__ __volatile__("inl %w1, %0" : "=a"(val) : "Nd"(0xCFC));
    return val;
}

static void cfg_write32(UINTN bus, UINTN dev, UINTN fn, UINTN reg, UINT32 val)
{
    UINT32 addr = 0x80000000u | ((UINT32)bus << 16) |
                  ((UINT32)(dev & 0x1F) << 11) |
                  ((UINT32)(fn & 7) << 8) | ((UINT32)reg & 0xFC);
    __asm__ __volatile__("outl %0, %w1" : : "a"(addr), "Nd"(0xCF8));
    __asm__ __volatile__("outl %0, %w1" : : "a"(val), "Nd"(0xCFC));
}

static inline UINT32 rd32(UINT32 base, UINT32 off)
{
    return *(volatile UINT32 *)(UINTN)(base + off);
}

static inline void wr32(UINT32 base, UINT32 off, UINT32 val)
{
    *(volatile UINT32 *)(UINTN)(base + off) = val;
    __asm__ __volatile__("mfence" ::: "memory");
}

static UINT64 boot_epoch(void)
{
    EFI_TIME t;
    long long e;

    uefi_call_wrapper(RT->GetTime, 2, &t, NULL);
    e = rt_epoch_from_efi_time(t.Year, t.Month, t.Day, t.Hour, t.Minute,
                               t.Second);
    return e > 0 ? (UINT64)e : 0ULL;
}

static void rt_process_card(UINT32 base, UINT32 bdf, UINT32 id, int codec_ok)
{
    rt_shadow_regs_t r;
    enum rt_guard_action act;
    UINT32 readback, restore, after_restore;

    r.id = id;
    r.en_sw = rd32(base, RT_FUSE_EN_SW_OVERRIDE);
    r.fuse_wdata = rd32(base, RT_FUSE_WDATA);
    r.floorsweep_plm = rd32(base, RT_FLOORSWEEP_PLM);
    r.pmgr_e5c4 = rd32(base, RT_PMGR_E5C4);
    r.pmgr_e2b0 = rd32(base, RT_PMGR_E2B0);
    r.pmgr_e2b4 = rd32(base, RT_PMGR_E2B4);
    r.fuse_ctrl = rd32(base, RT_FUSE_CTRL);
    r.fuse_debugctrl = rd32(base, RT_FUSE_DEBUGCTRL);
    r.debugctrl_plm = rd32(base, RT_DEBUGCTRL_PLM);
    r.ttu_old = rd32(base, RT_OPT_SM_TTU_EN);

    rprint(L"\n=== bdf=%06x RT/TTU ===\n", bdf);
    rprint(L"RT: id=%08x EN=%08x WDATA=%08x FS=%08x PMGR=%08x/%08x/%08x\n",
           id, r.en_sw, r.fuse_wdata, r.floorsweep_plm, r.pmgr_e5c4,
           r.pmgr_e2b0, r.pmgr_e2b4);
    rprint(L"RT: CTRL=%08x DEBUGCTRL=%08x DEBUGCTRL_PLM=%08x OPT_SM_TTU_EN=%08x codec_ok=%u\n",
           r.fuse_ctrl, r.fuse_debugctrl, r.debugctrl_plm, r.ttu_old,
           (UINT32)codec_ok);

    act = rt_guard_decide(&r, bdf, RT_SELECTED_ANY);
    if (!codec_ok) {
        rprint(L"RT RESULT SKIP: codec stage did not pass on this card\n");
        return;
    }
    if (act == RT_GUARD_SKIP) {
        rprint(L"RT RESULT SKIP: precondition or guard mismatch\n");
        return;
    }
    if (act == RT_GUARD_ALREADY_SET) {
        rprint(L"RT RESULT PASS: OPT_SM_TTU_EN already 1 (no write)\n");
        return;
    }

    wr32(base, RT_OPT_SM_TTU_EN, 1u);
    uefi_call_wrapper(BS->Stall, 1, 1000);
    readback = rd32(base, RT_OPT_SM_TTU_EN);
    if (rt_readback_ok(readback)) {
        rprint(L"RT RESULT PASS: wrote OPT_SM_TTU_EN=1 old=%08x readback=%08x\n",
               r.ttu_old, readback);
        return;
    }

    restore = rt_restore_value(r.ttu_old);
    wr32(base, RT_OPT_SM_TTU_EN, restore);
    uefi_call_wrapper(BS->Stall, 1, 1000);
    after_restore = rd32(base, RT_OPT_SM_TTU_EN);
    rprint(L"RT RESULT FAIL: wrote 1 old=%08x readback=%08x; restored=%08x after=%08x\n",
           r.ttu_old, readback, restore, after_restore);
}

/* returns 1 if card found and processed (even if skipped), 0 on allocation */
static UINTN process_card(UINTN bus, UINTN dev, UINTN fn)
{
    UINT32 id = cfg_read32(bus, dev, fn, 0x00);
    UINT32 cmd, bar0, barhi = 0, base, type;
    UINT32 en, wd, fs, e5c4, e2b0, e2b4;
    UINT32 old_nd, old_ne, st_nd, st_ne, def_nd, def_ne, ctrl_nd, ctrl_ne, pmc;
    UINT32 tgt_nd, tgt_ne, rb_nd, rb_ne, rst_nd, rst_ne;
    UINT32 bdf;

    if (id != 0x1E0910DEu) return 0;
    bdf = rt_bdf_encode((UINT32)bus, (UINT32)dev, (UINT32)fn);

    kprint(L"\n=== %02x:%02x.%x CMP50HX id=%08x ===\n",
           (UINT32)bus, (UINT32)dev, (UINT32)fn, id);
    cmd = cfg_read32(bus, dev, fn, 0x04);
    if ((cmd & 0x2u) == 0) {
        kprint(L"MEM decode off (cmd=%08x) -> enabling MEM\n", cmd);
        cfg_write32(bus, dev, fn, 0x04, cmd | 0x2u);
    }
    bar0 = cfg_read32(bus, dev, fn, 0x10);
    if (bar0 & 1u) {
        kprint(L"BAR0 is I/O (%08x) - skip\n", bar0);
        rprint(L"\n=== bdf=%06x RT/TTU ===\nRT RESULT SKIP: BAR0 is I/O\n", bdf);
        return 1;
    }
    type = (bar0 >> 1) & 3u;
    if (type == 2u) {
        barhi = cfg_read32(bus, dev, fn, 0x14);
        if (barhi != 0) {
            kprint(L"BAR0 >4GB (%08x:%08x) - unsupported\n", barhi, bar0);
            rprint(L"\n=== bdf=%06x RT/TTU ===\nRT RESULT SKIP: BAR0 >4GB\n", bdf);
            return 1;
        }
    }
    base = bar0 & ~0xFu;
    if (!base || base == 0xFFFFFFF0u) {
        kprint(L"BAR0 invalid (%08x) - skip\n", bar0);
        rprint(L"\n=== bdf=%06x RT/TTU ===\nRT RESULT SKIP: invalid BAR0\n", bdf);
        return 1;
    }
    kprint(L"cmd=%08x BAR0=%08x\n", cmd, base);

    en = rd32(base, 0x21040);
    wd = rd32(base, 0x2100C);
    fs = rd32(base, 0x210DC);
    e5c4 = rd32(base, 0xE5C4);
    e2b0 = rd32(base, 0xE2B0);
    e2b4 = rd32(base, 0xE2B4);
    old_nd = rd32(base, 0x21378);
    old_ne = rd32(base, 0x21414);
    st_nd = rd32(base, 0x21C24);
    st_ne = rd32(base, 0x21D68);
    def_nd = rd32(base, 0x215E0);
    def_ne = rd32(base, 0x215DC);
    ctrl_nd = rd32(base, 0x21824);
    ctrl_ne = rd32(base, 0x21968);
    pmc = rd32(base, 0x200);

    kprint(L"gates EN=%08x WDATA=%08x FS=%08x E5C4=%08x E2B0=%08x E2B4=%08x\n",
           en, wd, fs, e5c4, e2b0, e2b4);
    kprint(L"pre NVDEC=%08x/%08x NVENC=%08x/%08x def=%08x/%08x ctrl=%08x/%08x pmc=%08x\n",
           old_nd, st_nd, old_ne, st_ne, def_nd, def_ne, ctrl_nd, ctrl_ne, pmc);

    if (en != 1 || wd != 0 || fs != 0xFFFFFFFFu || e5c4 != 0xFFFFFFFFu ||
        e2b0 != 0xFFFFFFFFu || e2b4 != 0xFFFFFFFFu) {
        kprint(L"RESULT SKIP: gates/preconditions not open\n");
        rt_process_card(base, bdf, id, 0);
        return 1;
    }

    /* Accept only the stock (7/3) or already-cleared (6/0) fuse values.
     * A poisoned or transient read must never become a write. */
    if (!((old_nd == 0x7u || old_nd == 0x6u) &&
          (old_ne == 0x3u || old_ne == 0x0u))) {
        kprint(L"RESULT SKIP: implausible fuse values NVDEC=%08x NVENC=%08x\n",
               old_nd, old_ne);
        rt_process_card(base, bdf, id, 0);
        return 1;
    }

    /* Proven working values: bit 0 of NVDEC is the actual engine enable,
     * bits 1..2 describe the absent NVDEC1/2; NVENC target is 0x0. */
    tgt_nd = 0x6u;
    tgt_ne = 0x0u;

    wr32(base, 0x21378, tgt_nd);
    wr32(base, 0x21414, tgt_ne);
    uefi_call_wrapper(BS->Stall, 1, 1000);
    rb_nd = rd32(base, 0x21378);
    rb_ne = rd32(base, 0x21414);
    rst_nd = rd32(base, 0x21C24);
    rst_ne = rd32(base, 0x21D68);
    kprint(L"wrote NVDEC=%08x NVENC=%08x -> readback %08x/%08x status %08x/%08x\n",
           tgt_nd, tgt_ne, rb_nd, rb_ne, rst_nd, rst_ne);

    if (rb_nd != tgt_nd || rb_ne != tgt_ne ||
        rst_nd != 0x6u || rst_ne != 0x2u) {
        kprint(L"RESULT FAIL: readback/status mismatch; restoring old values\n");
        wr32(base, 0x21378, old_nd);
        wr32(base, 0x21414, old_ne);
        uefi_call_wrapper(BS->Stall, 1, 1000);
        kprint(L"restored NVDEC=%08x NVENC=%08x status=%08x/%08x\n",
               rd32(base, 0x21378), rd32(base, 0x21414),
               rd32(base, 0x21C24), rd32(base, 0x21D68));
        rt_process_card(base, bdf, id, 0);
        return 1;
    }
    kprint(L"RESULT PASS: NVDEC_DISABLE=%08x NVENC_DISABLE=%08x (left cleared for driver init)\n",
           rb_nd, rb_ne);
    rt_process_card(base, bdf, id, 1);
    return 1;
}

static EFI_STATUS chainload_ubuntu(EFI_HANDLE ImageHandle)
{
    EFI_LOADED_IMAGE *li = NULL;
    EFI_DEVICE_PATH *dp = NULL;
    EFI_HANDLE child = NULL;
    EFI_STATUS st;
    CHAR16 *ts = NULL;

    st = uefi_call_wrapper(BS->HandleProtocol, 3, ImageHandle,
                           &li_guid, (void **)&li);
    if (EFI_ERROR(st) || !li || !li->DeviceHandle) {
        kprint(L"CHAIN: LoadedImage/DeviceHandle unavailable (%08llx)\n", (UINT64)st);
        return EFI_NOT_FOUND;
    }
    dp = FileDevicePath(li->DeviceHandle, L"\\EFI\\ubuntu\\shimx64.efi");
    if (!dp) {
        kprint(L"CHAIN: FileDevicePath failed\n");
        return EFI_NOT_FOUND;
    }
    ts = DevicePathToStr(dp);
    if (ts) {
        kprint(L"CHAIN: LoadImage %s\n", ts);
        FreePool(ts);
    }
    st = uefi_call_wrapper(BS->LoadImage, 6, FALSE, ImageHandle, dp, NULL, 0, &child);
    if (EFI_ERROR(st) || !child) {
        kprint(L"CHAIN: LoadImage failed %08llx\n", (UINT64)st);
        return EFI_NOT_FOUND;
    }
    kprint(L"CHAIN: StartImage shim\n");
    st = uefi_call_wrapper(BS->StartImage, 3, child, NULL, NULL);
    kprint(L"CHAIN: StartImage returned %08llx\n", (UINT64)st);
    return st;
}

EFI_STATUS efi_main(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
    UINTN b, d, f;
    UINTN found = 0;
    UINT64 epoch;

    InitializeLib(ImageHandle, SystemTable);
    g_IH = ImageHandle;
    log_clear_path(CODEC_LOG_PATH);
    log_clear_path(RT_LOG_PATH);
    kprint(L"\n=== CMP50HX CODEC + RT/TTU FUSE-SHADOW CLEAR (second stage after NVUU) ===\n");
    rprint(L"=== CMP50HX RT/TTU FUSE-SHADOW ACTIVATION ===\n");
    epoch = boot_epoch();
    kprint(L"BOOT_EPOCH=%llu\n", epoch);
    rprint(L"BOOT_EPOCH=%llu\n", epoch);

    for (b = 0; b < 256; b++) {
        for (d = 0; d < 32; d++) {
            UINT32 id = cfg_read32(b, d, 0, 0);
            if (id == 0xFFFFFFFFu || (id & 0xFFFFu) == 0) continue;
            if (process_card(b, d, 0)) found++;
            if ((cfg_read32(b, d, 0, 0x0C) & 0x00800000u) != 0) {
                for (f = 1; f < 8; f++)
                    if (process_card(b, d, f)) found++;
            }
        }
    }
    kprint(L"\ncards processed: %u\n", (UINT32)found);
    rprint(L"\ncards processed: %u\n", (UINT32)found);
    if (!found)
        kprint(L"WARNING: no CMP50HX 10de:1e09 found\n");

    {
        EFI_STATUS st = chainload_ubuntu(ImageHandle);
        kprint(L"RESULT CHAIN=%08llx -> returning to firmware\n", (UINT64)st);
    }
    return EFI_NOT_FOUND;
}
