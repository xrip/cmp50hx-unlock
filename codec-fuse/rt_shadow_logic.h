/*
 * Pure guard/validation logic for the CMP 50HX RT/TTU fuse-shadow write.
 * Shared by the second-stage UEFI application and the host guard test.
 * No EFI headers here.
 */
#ifndef CMP50_RT_SHADOW_LOGIC_H
#define CMP50_RT_SHADOW_LOGIC_H

#include <stdint.h>

#define RT_VID_DID_CMP50HX 0x1E0910DEu

#define RT_FUSE_CTRL 0x00021000u
#define RT_FUSE_WDATA 0x0002100Cu
#define RT_FUSE_EN_SW_OVERRIDE 0x00021040u
#define RT_FUSE_DEBUGCTRL 0x00021060u
#define RT_FLOORSWEEP_PLM 0x000210DCu
#define RT_DEBUGCTRL_PLM 0x000210E0u
#define RT_OPT_SM_TTU_EN 0x00021168u
#define RT_PMGR_E5C4 0x0000E5C4u
#define RT_PMGR_E2B0 0x0000E2B0u
#define RT_PMGR_E2B4 0x0000E2B4u

#define RT_FUSE_CTRL_STATE_IDLE 0x00040000u
#define RT_FUSE_CTRL_STATE_MASK 0x001F0000u
#define RT_FUSE_CTRL_CMD_MASK 0x00000003u
#define RT_DEBUGCTRL_PLM_OPEN_BIT 0x00000010u
#define RT_SELECTED_ANY 0xFFFFFFFFu
#define RT_BOOT_EPOCH_TOLERANCE_S 300LL

typedef struct {
    uint32_t id;
    uint32_t en_sw;
    uint32_t fuse_wdata;
    uint32_t floorsweep_plm;
    uint32_t pmgr_e5c4;
    uint32_t pmgr_e2b0;
    uint32_t pmgr_e2b4;
    uint32_t fuse_ctrl;
    uint32_t fuse_debugctrl;
    uint32_t debugctrl_plm;
    uint32_t ttu_old;
} rt_shadow_regs_t;

enum rt_guard_action {
    RT_GUARD_ALLOW_WRITE = 0,
    RT_GUARD_ALREADY_SET = 1,
    RT_GUARD_SKIP = 2
};

static inline int rt_is_bad_value(uint32_t v) {
    return (v == 0xFFFFFFFFu) || ((v & 0xFFFF0000u) == 0xBADF0000u);
}

static inline uint32_t rt_bdf_encode(uint32_t bus, uint32_t dev, uint32_t fn) {
    return (bus << 8) | ((dev & 0x1Fu) << 3) | (fn & 0x7u);
}

/*
 * Decide whether the RT fuse shadow may be written on this card.
 * Every precondition is fail-closed; no write is allowed unless all match.
 */
static inline enum rt_guard_action rt_guard_decide(
    const rt_shadow_regs_t *r, uint32_t card_bdf, uint32_t selected_bdf) {
    if (r == 0) {
        return RT_GUARD_SKIP;
    }
    if (r->id != RT_VID_DID_CMP50HX) {
        return RT_GUARD_SKIP;
    }
    if (selected_bdf != RT_SELECTED_ANY && card_bdf != selected_bdf) {
        return RT_GUARD_SKIP;
    }
    if (r->en_sw != 1u || r->fuse_wdata != 0u) {
        return RT_GUARD_SKIP;
    }
    if (r->floorsweep_plm != 0xFFFFFFFFu || r->pmgr_e5c4 != 0xFFFFFFFFu ||
        r->pmgr_e2b0 != 0xFFFFFFFFu || r->pmgr_e2b4 != 0xFFFFFFFFu) {
        return RT_GUARD_SKIP;
    }
    if (r->fuse_debugctrl != 0u) {
        return RT_GUARD_SKIP;
    }
    if ((r->debugctrl_plm & RT_DEBUGCTRL_PLM_OPEN_BIT) == 0u) {
        return RT_GUARD_SKIP;
    }
    if (rt_is_bad_value(r->fuse_ctrl)) {
        return RT_GUARD_SKIP;
    }
    if ((r->fuse_ctrl & RT_FUSE_CTRL_STATE_MASK) !=
            RT_FUSE_CTRL_STATE_IDLE ||
        (r->fuse_ctrl & RT_FUSE_CTRL_CMD_MASK) != 0u) {
        return RT_GUARD_SKIP;
    }
    if (r->ttu_old == 1u) {
        return RT_GUARD_ALREADY_SET;
    }
    if (r->ttu_old == 0u) {
        return RT_GUARD_ALLOW_WRITE;
    }
    return RT_GUARD_SKIP;
}

/* Return 1 when the post-write readback is exactly the target value 1. */
static inline int rt_readback_ok(uint32_t readback) {
    return readback == 1u;
}

/* Value to restore after a failed readback (the only accepted old values). */
static inline uint32_t rt_restore_value(uint32_t ttu_old) {
    return (ttu_old == 1u) ? 1u : 0u;
}

/* ---------- Boot timestamp written by EFI and checked by verify.sh -------- */

static inline int rt_is_leap_year(unsigned year) {
    return (year % 4u == 0u && year % 100u != 0u) || (year % 400u == 0u);
}

static inline long long rt_days_from_civil(long long y, unsigned m,
                                           unsigned d) {
    y -= (m <= 2u);
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy =
        (153u * (m + (m > 2u ? (unsigned)-3 : 9u)) + 2u) / 5u + d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097LL + (long long)doe - 719468LL;
}

/*
 * Convert a UTC date/time to Unix seconds. Returns -1 for an invalid date,
 * a leap second is clamped to second 59. The valid range starts at 1970.
 */
static inline long long rt_epoch_from_efi_time(unsigned year, unsigned month,
                                                unsigned day, unsigned hour,
                                                unsigned minute,
                                                unsigned second) {
    static const unsigned char mdays[12] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (year < 1970u || year > 9999u || month < 1u || month > 12u ||
        day < 1u || hour > 23u || minute > 59u || second > 60u) {
        return -1;
    }
    unsigned dim = mdays[month - 1u];
    if (month == 2u && rt_is_leap_year(year)) {
        dim = 29u;
    }
    if (day > dim) {
        return -1;
    }
    if (second > 59u) {
        second = 59u;
    }
    return rt_days_from_civil((long long)year, month, day) * 86400LL +
           (long long)hour * 3600LL + (long long)minute * 60LL +
           (long long)second;
}

/* Log is fresh when EFI wrote it within tolerance of the OS boot time. */
static inline int rt_boot_epoch_fresh(unsigned long long efi_epoch,
                                      unsigned long long boot_epoch) {
    if (efi_epoch == 0ULL || boot_epoch == 0ULL) {
        return 0;
    }
    unsigned long long diff = (efi_epoch > boot_epoch)
                                  ? (efi_epoch - boot_epoch)
                                  : (boot_epoch - efi_epoch);
    return diff <= (unsigned long long)RT_BOOT_EPOCH_TOLERANCE_S;
}

#endif /* CMP50_RT_SHADOW_LOGIC_H */
