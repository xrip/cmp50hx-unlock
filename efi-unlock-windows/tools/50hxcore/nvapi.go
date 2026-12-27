package hxcore

import (
	"fmt"
	"syscall"
	"unsafe"
)

// NVAPI P-state forcing (nvapi64.dll QueryInterface), same entry points the
// Linux idle governor uses. RM SET_PCIE_SPEED is rejected with 0x56 while
// the GPU sits in P0 (verified on CMP 50HX TU102, driver 616.92: SET_PCIE_SPEED
// returns 0x56 in P0 and NV_OK in forced P8, matching the CMP 40HX report
// in cmpunlocker#50). ForcePstateP8 pins the card to P8 for the duration
// of one RM training attempt; the returned release func restores AUTO.

var (
	modNvapi        = syscall.NewLazyDLL("nvapi64.dll")
	procNvapiQueryI = modNvapi.NewProc("nvapi_QueryInterface")
)

const (
	nvapiInitializeID     = 0x0150E828
	nvapiUnloadID         = 0xD22BDD7E
	nvapiEnumPhysicalGPUs = 0xE5AC921F
	nvapiGPUGetBusID      = 0x1BE0B8E5
	nvapiGPUSetForcePstate = 0x025BFB10

	nvapiPstateP8   = 8
	nvapiPstateAuto = 16
)

func nvapiQuery(id uint32) uintptr {
	r, _, _ := procNvapiQueryI.Call(uintptr(id))
	return r
}

func nvapiCall(fn uintptr, args ...uintptr) int32 {
	r, _, _ := syscall.SyscallN(fn, args...)
	return int32(r)
}

// ForcePstateP8 forces the CMP 50HX (PCI bus gpuBus) to P8 via NVAPI and
// returns a release func that restores AUTO P-state. ok=false when NVAPI
// or the GPU handle is unavailable (caller then skips RM training).
func ForcePstateP8(gpuBus uint32) (func(), bool) {
	initFn := nvapiQuery(nvapiInitializeID)
	if initFn == 0 {
		return nil, false
	}
	if st := nvapiCall(initFn); st != 0 {
		fmt.Printf("[NVAPI] Initialize failed: 0x%08x\n", uint32(st))
		return nil, false
	}
	unloadFn := nvapiQuery(nvapiUnloadID)
	enumFn := nvapiQuery(nvapiEnumPhysicalGPUs)
	busFn := nvapiQuery(nvapiGPUGetBusID)
	forceFn := nvapiQuery(nvapiGPUSetForcePstate)
	if enumFn == 0 || busFn == 0 || forceFn == 0 {
		if unloadFn != 0 {
			nvapiCall(unloadFn)
		}
		return nil, false
	}
	var handles [32]uintptr
	var count uint32
	st := nvapiCall(enumFn, uintptr(unsafe.Pointer(&handles[0])), uintptr(unsafe.Pointer(&count)))
	if st != 0 || count == 0 {
		fmt.Printf("[NVAPI] EnumPhysicalGPUs failed: 0x%08x count=%d\n", uint32(st), count)
		if unloadFn != 0 {
			nvapiCall(unloadFn)
		}
		return nil, false
	}
	var forced []uintptr
	for i := uint32(0); i < count; i++ {
		var busID uint32
		if nvapiCall(busFn, handles[i], uintptr(unsafe.Pointer(&busID))) != 0 {
			continue
		}
		// Windows NVAPI bus id for 01:00.0 reads back as 0x1 (plain bus
		// number); accept the common packed forms too.
		if busID != gpuBus && (busID&0xFF) != gpuBus &&
			((busID>>8)&0xFF) != gpuBus && ((busID>>16)&0xFF) != gpuBus {
			continue
		}
		forced = append(forced, handles[i])
	}
	if len(forced) == 0 && count == 1 {
		forced = append(forced, handles[0])
	}
	if len(forced) == 0 {
		fmt.Printf("[NVAPI] no GPU handle matched bus %d (count=%d)\n", gpuBus, count)
		if unloadFn != 0 {
			nvapiCall(unloadFn)
		}
		return nil, false
	}
	okAny := false
	for _, h := range forced {
		st := nvapiCall(forceFn, h, nvapiPstateP8, 0)
		fmt.Printf("[NVAPI] ForcePstate(P8) handle=0x%x -> 0x%08x\n", h, uint32(st))
		if st == 0 {
			okAny = true
		}
	}
	if !okAny {
		if unloadFn != 0 {
			nvapiCall(unloadFn)
		}
		return nil, false
	}
	release := func() {
		for _, h := range forced {
			st := nvapiCall(forceFn, h, nvapiPstateAuto, 0)
			fmt.Printf("[NVAPI] ForcePstate(AUTO) handle=0x%x -> 0x%08x\n", h, uint32(st))
		}
		if unloadFn != 0 {
			nvapiCall(unloadFn)
		}
	}
	return release, true
}
