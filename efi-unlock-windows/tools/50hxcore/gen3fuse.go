package hxcore

import (
	"fmt"
	"syscall"
	"time"
)

// Volatile Gen3 fuse-shadow unlock for TU102 CMP 50HX (Windows BYOVD path),
// ported from the Linux patch-01 stage (s_cmp50ClearGen3Fuses) and the
// CMP 40HX method (Cyridd/cmpunlocker tu_unlock_gen3):
//
//   - Snapshot the 960 fuse-shadow registers 0x21100..0x21ffc.
//   - Set DEBUGCTRL (0x21060) bit 5 and issue FUSECTRL=CMD_SENSE_CTRL (3):
//     Row 0/1 resense as zero, which drops the silicon DISABLE_SW_OVERRIDE
//     latch. FUSE_WDATA stays 0; CMD_WRITE is never issued (no OTP burn).
//   - EN_SW_OVERRIDE (0x21040) = 1, restore every non-masked snapshot
//     shadow (skipping the three Gen3 shadows, 0xbadf* poison reads and
//     0xffffffff) so SEC2/GSP return to production mode.
//   - Write 0 to OPT_DISABLE_GEN3_SPEED (0x21250), OPT_PCIE_BOOT_GEN23_DIS
//     (0x2157c) and OPT_PCIE_BOOT_GEN3_DIS (0x21580), verify everything,
//     then close DEBUGCTRL_PLM (0x210e0) again.
//
// The stage needs DEBUGCTRL_PLM open (bit 4 set), the same way the Gen2
// policy writes need XP3G_PLM0 open. On Windows the open driver (GSP-RM)
// opens the XP3G gate during init; if DEBUGCTRL_PLM is closed the stage
// logs FUSE_BLOCKED and the caller falls back to the Gen2 policy — the
// card keeps working, just at Gen2.

const (
	fuseCtrlOff     = 0x21000
	fuseWdataOff    = 0x2100C
	fuseEnOvrOff    = 0x21040
	fuseDbgCtrlOff  = 0x21060
	fuseDbgPlmOff   = 0x210E0
	fuseShadowStart = 0x21100
	fuseShadowCount = (0x22000 - fuseShadowStart) / 4
	fuseGen3Dis     = 0x21250 // OPT_DISABLE_GEN3_SPEED
	fuseGen23Dis    = 0x2157C // OPT_PCIE_BOOT_GEN23_DIS
	fuseBootGen3Dis = 0x21580 // OPT_PCIE_BOOT_GEN3_DIS
	fusePrivSecEn   = 0x21434 // OPT_PRIV_SEC_EN
	fuseGspDebugDis = 0x2174C // OPT_GSP_DEBUG_DIS
	sec2ScpCtlStat  = 0x840408
	gspScpCtlStat   = 0x110408
	scpDebugModeBit = 1 << 20
)

func fusePoisoned(v uint32) bool {
	return (v & 0xFFFF0000) == 0xBADF0000
}

func fuseSenseCtrlZero(th syscall.Handle, bar0Phys uint64) bool {
	rd := func(off uint64) uint32 {
		v, _ := TSRead(th, bar0Phys+off)
		return v
	}
	if rd(fuseWdataOff) != 0 {
		return false
	}
	_ = TSWrite(th, bar0Phys+fuseCtrlOff, 3) // CMD_SENSE_CTRL
	for i := 0; i < 5000; i++ {
		c := rd(fuseCtrlOff)
		if fusePoisoned(c) {
			_ = TSWrite(th, bar0Phys+fuseCtrlOff, 0)
			return false
		}
		if i > 5 && (c&0x1F0000) == (4<<16) { // STATE_IDLE
			_ = TSWrite(th, bar0Phys+fuseCtrlOff, 0)
			return rd(fuseWdataOff) == 0
		}
		if i%50 == 49 {
			time.Sleep(time.Millisecond)
		}
	}
	_ = TSWrite(th, bar0Phys+fuseCtrlOff, 0)
	return false
}

// ClearGen3Fuses clears the three Gen3-disable fuse shadows through the
// ThrottleStop MMIO channel. Returns true only when all three read back 0
// with SEC2/GSP back in production mode. Every failure path restores
// DEBUGCTRL and closes the gate; the caller decides the Gen2 fallback.
func ClearGen3Fuses(th syscall.Handle, bar0Phys uint64) bool {
	rd := func(off uint64) uint32 {
		v, _ := TSRead(th, bar0Phys+off)
		return v
	}
	wr := func(off uint64, val uint32) {
		_ = TSWrite(th, bar0Phys+off, val)
	}

	fmt.Printf("[Gen3] fuse shadows: GEN3_SPEED(0x21250)=0x%08X GEN23(0x2157C)=0x%08X BOOT_GEN3(0x21580)=0x%08X DEBUGCTRL_PLM(0x210E0)=0x%08X\n",
		rd(fuseGen3Dis), rd(fuseGen23Dis), rd(fuseBootGen3Dis), rd(fuseDbgPlmOff))
	if rd(fuseGen3Dis) == 0 && rd(fuseGen23Dis) == 0 && rd(fuseBootGen3Dis) == 0 {
		fmt.Println("[Gen3] FUSE_ALREADY_CLEAR (Gen3 disable shadows already 0)")
		return true
	}

	ctrl := rd(fuseCtrlOff)
	dbg := rd(fuseDbgCtrlOff)
	if fusePoisoned(ctrl) || fusePoisoned(dbg) ||
		(ctrl&0x1F0000) != (4<<16) || (ctrl&3) != 0 ||
		rd(fuseWdataOff) != 0 || (rd(fuseDbgPlmOff)&0x10) == 0 {
		fmt.Printf("[Gen3] FUSE_BLOCKED preflight: ctrl=0x%08X dbg=0x%08X dbgplm=0x%08X wdata=0x%08X (DEBUGCTRL_PLM gate closed or fuse controller busy) - falling back to Gen2 policy\n",
			ctrl, dbg, rd(fuseDbgPlmOff), rd(fuseWdataOff))
		return false
	}

	pre := make([]uint32, fuseShadowCount)
	for i := range pre {
		pre[i] = rd(fuseShadowStart + uint64(i)*4)
	}

	wr(fuseDbgCtrlOff, dbg|0x20) // DEBUGCTRL.SENSE_ZERO
	ok := fuseSenseCtrlZero(th, bar0Phys)
	wr(fuseDbgCtrlOff, dbg)
	if !ok {
		fmt.Printf("[Gen3] FUSE_BLOCKED sense failed: ctrl=0x%08X - falling back to Gen2 policy\n", rd(fuseCtrlOff))
		wr(fuseDbgPlmOff, 0xFFFFFF8F)
		return false
	}

	wr(fuseEnOvrOff, 1)
	restored := 0
	for i, val := range pre {
		off := uint64(fuseShadowStart + i*4)
		if off == fuseGen3Dis || off == fuseGen23Dis || off == fuseBootGen3Dis {
			continue
		}
		if fusePoisoned(val) || val == 0xFFFFFFFF {
			continue
		}
		if rd(off) != val {
			wr(off, val)
			if rd(off) == val {
				restored++
			}
		}
	}
	wr(fuseGen3Dis, 0)
	wr(fuseGen23Dis, 0)
	wr(fuseBootGen3Dis, 0)
	time.Sleep(time.Millisecond)

	ok = rd(fuseEnOvrOff) == 1 &&
		rd(fuseGen3Dis) == 0 && rd(fuseGen23Dis) == 0 && rd(fuseBootGen3Dis) == 0 &&
		rd(fusePrivSecEn) == 1 && rd(fuseGspDebugDis) == 1 &&
		!fusePoisoned(rd(sec2ScpCtlStat)) && !fusePoisoned(rd(gspScpCtlStat)) &&
		(rd(sec2ScpCtlStat)&scpDebugModeBit) == 0 &&
		(rd(gspScpCtlStat)&scpDebugModeBit) == 0 &&
		rd(fuseWdataOff) == 0
	if ok {
		fmt.Printf("[Gen3] FUSE_PASS restored=%d shadows (SEC2/GSP production mode, wdata=0)\n", restored)
	} else {
		fmt.Printf("[Gen3] FUSE_VERIFY_FAIL restored=%d en=0x%08X gen3=0x%08X/0x%08X/0x%08X privsec=0x%08X scp=0x%08X/0x%08X wdata=0x%08X - falling back to Gen2 policy\n",
			restored, rd(fuseEnOvrOff),
			rd(fuseGen3Dis), rd(fuseGen23Dis), rd(fuseBootGen3Dis),
			rd(fusePrivSecEn), rd(sec2ScpCtlStat), rd(gspScpCtlStat), rd(fuseWdataOff))
	}
	wr(fuseDbgPlmOff, 0xFFFFFF8F) // close the gate again
	return ok
}
