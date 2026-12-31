#include <assert.h>
#include <stdio.h>
#include "rt_shadow_logic.h"

static rt_shadow_regs_t valid_regs(void) {
    rt_shadow_regs_t r;
    r.id = RT_VID_DID_CMP50HX;
    r.en_sw = 1u;
    r.fuse_wdata = 0u;
    r.floorsweep_plm = 0xFFFFFFFFu;
    r.pmgr_e5c4 = 0xFFFFFFFFu;
    r.pmgr_e2b0 = 0xFFFFFFFFu;
    r.pmgr_e2b4 = 0xFFFFFFFFu;
    r.fuse_ctrl = 0xC0040000u;
    r.fuse_debugctrl = 0u;
    r.debugctrl_plm = 0xFFFFFFFFu;
    r.ttu_old = 0u;
    return r;
}

int main(void) {
    const uint32_t selected = rt_bdf_encode(0x82, 0, 0);
    const uint32_t card = selected;
    rt_shadow_regs_t r;

    /* 1. valid stock 0 -> write 1. */
    r = valid_regs();
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_ALLOW_WRITE);

    /* 2. already 1 -> idempotent success without write. */
    r = valid_regs();
    r.ttu_old = 1u;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_ALREADY_SET);

    /* 3. EN_SW_OVERRIDE != 1. */
    r = valid_regs();
    r.en_sw = 0u;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_SKIP);

    /* 4. FUSE_WDATA != 0. */
    r = valid_regs();
    r.fuse_wdata = 1u;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_SKIP);

    /* 5. FLOORSWEEP_PLM closed. */
    r = valid_regs();
    r.floorsweep_plm = 0xFFFFFFEFu;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_SKIP);

    /* 6. Any PMGR gate closed. */
    r = valid_regs();
    r.pmgr_e5c4 = 0u;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_SKIP);
    r = valid_regs();
    r.pmgr_e2b0 = 0u;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_SKIP);
    r = valid_regs();
    r.pmgr_e2b4 = 0u;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_SKIP);

    /* 7. FUSE_CTRL busy (0xc0060000) or cmd != 0 (0xc0040001). */
    r = valid_regs();
    r.fuse_ctrl = 0xC0060000u;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_SKIP);
    r = valid_regs();
    r.fuse_ctrl = 0xC0040001u;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_SKIP);

    /* 8. DEBUGCTRL != 0 (sense still armed). */
    r = valid_regs();
    r.fuse_debugctrl = 0x20u;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_SKIP);

    /* 9. DEBUGCTRL_PLM bit 4 clear (value seen after GSP loads). */
    r = valid_regs();
    r.debugctrl_plm = 0xFFFFFFEFu;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_SKIP);

    /* 10. Existing TTU value outside {0,1}. */
    r = valid_regs();
    r.ttu_old = 2u;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_SKIP);
    r = valid_regs();
    r.ttu_old = 0xBADF5040u;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_SKIP);

    /* 11. Different BDF / wrong device ID. */
    r = valid_regs();
    assert(rt_guard_decide(&r, rt_bdf_encode(3, 0, 0), selected) ==
           RT_GUARD_SKIP);
    r = valid_regs();
    r.id = 0x1E0710DEu;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_SKIP);

    /* 12. Bad readback -> failure and restore old value. */
    assert(rt_readback_ok(1u) == 1);
    assert(rt_readback_ok(0u) == 0);
    assert(rt_readback_ok(2u) == 0);
    assert(rt_restore_value(0u) == 0u);

    /* Extra: wildcard selected BDF accepts all cards; poison control fails. */
    r = valid_regs();
    assert(rt_guard_decide(&r, rt_bdf_encode(3, 0, 0), RT_SELECTED_ANY) ==
           RT_GUARD_ALLOW_WRITE);
    r = valid_regs();
    r.fuse_ctrl = 0xBADF5040u;
    assert(rt_guard_decide(&r, card, selected) == RT_GUARD_SKIP);

    /* Extra: EFI_TIME -> Unix epoch conversion and freshness window. */
    assert(rt_epoch_from_efi_time(1970, 1, 1, 0, 0, 0) == 0);
    assert(rt_epoch_from_efi_time(2000, 1, 1, 0, 0, 0) == 946684800);
    assert(rt_epoch_from_efi_time(2026, 12, 31, 2, 0, 0) == 1798682400);
    assert(rt_epoch_from_efi_time(2038, 1, 19, 3, 14, 7) == 2147483647);
    assert(rt_epoch_from_efi_time(2024, 2, 29, 0, 0, 0) > 0);
    assert(rt_epoch_from_efi_time(2023, 2, 29, 0, 0, 0) == -1);
    assert(rt_epoch_from_efi_time(2026, 13, 1, 0, 0, 0) == -1);
    assert(rt_epoch_from_efi_time(2026, 12, 31, 23, 59, 60) ==
           rt_epoch_from_efi_time(2026, 12, 31, 23, 59, 59));
    assert(rt_boot_epoch_fresh(1000, 1000) == 1);
    assert(rt_boot_epoch_fresh(1300, 1000) == 1);
    assert(rt_boot_epoch_fresh(1301, 1000) == 0);
    assert(rt_boot_epoch_fresh(1000, 1301) == 0);
    assert(rt_boot_epoch_fresh(0, 1000) == 0);

    printf("PASS: 12 RT guard/readback cases + 2 extras + epoch tests\n");
    return 0;
}
