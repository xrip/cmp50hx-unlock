package hxcore

import (
	"encoding/binary"
	"errors"
	"fmt"
	"runtime"
	"syscall"
	"time"
	"unsafe"

	"golang.org/x/sys/windows"
)

var (
	modGdi32                = syscall.NewLazyDLL("gdi32.dll")
	procD3DKMTEnumAdapters2 = modGdi32.NewProc("D3DKMTEnumAdapters2")
	procD3DKMTEscape        = modGdi32.NewProc("D3DKMTEscape")
	procD3DKMTCloseAdapter  = modGdi32.NewProc("D3DKMTCloseAdapter")
)

type d3dkmtLuid struct {
	LowPart  uint32
	HighPart int32
}

type d3dkmtAdapterInfo struct {
	HAdapter                     uint32
	AdapterLuid                  d3dkmtLuid
	NumOfSources                 uint32
	BPresentMoveRegionsPreferred int32
}

type d3dkmtEnumAdapters2 struct {
	NumAdapters uint32
	_pad        uint32
	PAdapters   uintptr
}

type d3dkmtEscape struct {
	HAdapter              uint32
	HDevice               uint32
	Type                  uint32
	Flags                 uint32
	PPrivateDriverData    uintptr
	PrivateDriverDataSize uint32
	HContext              uint32
}

type d3dkmtCloseAdapter struct {
	HAdapter uint32
}

// RmGPUInfo holds live per-GPU PCIe and BAR1 state queried through nvlddmkm RM.
type RmGPUInfo struct {
	GpuID       uint32
	Domain      uint32
	Bus         uint16
	Slot        uint16
	BDF         uint32 // bus<<8 | slot<<3
	Transport   string
	Link        RmLinkInfo
	RebarOK     bool
	RebarSizeMB uint32
	RebarOn     bool
}

type rmTransport interface {
	name() string
	escape(buf []byte) error
}

type d3dkmtTransport struct {
	hAdapter uint32
}

func (t *d3dkmtTransport) name() string {
	return fmt.Sprintf("D3DKMTEscape(adapter=0x%x)", t.hAdapter)
}

func (t *d3dkmtTransport) escape(buf []byte) error {
	if len(buf) == 0 {
		return errors.New("empty escape buffer")
	}
	req := d3dkmtEscape{
		HAdapter:              t.hAdapter,
		Type:                  0,
		PPrivateDriverData:    uintptr(unsafe.Pointer(&buf[0])),
		PrivateDriverDataSize: uint32(len(buf)),
	}
	r, _, _ := procD3DKMTEscape.Call(uintptr(unsafe.Pointer(&req)))
	runtime.KeepAlive(buf)
	if int32(r) < 0 {
		return fmt.Errorf("D3DKMTEscape failed: NTSTATUS=0x%08x", uint32(r))
	}
	return nil
}

type nvAdminTransport struct {
	handle    windows.Handle
	adapterID uint32
}

func (t *nvAdminTransport) name() string {
	return fmt.Sprintf("NvAdminDevice(adapter=0x%x)", t.adapterID)
}

func (t *nvAdminTransport) escape(buf []byte) error {
	wrapped := wrapNvAdminEscape(t.adapterID, buf)
	var returned uint32
	err := windows.DeviceIoControl(
		t.handle,
		ioctlNvAdminEscape,
		&wrapped[0], uint32(len(wrapped)),
		&wrapped[0], uint32(len(wrapped)),
		&returned, nil,
	)
	if err != nil {
		return fmt.Errorf("DeviceIoControl(NvAdminEscape) failed: %w", err)
	}
	copy(buf, wrapped[nvAdminHeaderBytes:])
	return nil
}

type rmSession struct {
	tr        rmTransport
	usePtrEsc bool
	hClient   uint32
}

func (s *rmSession) alloc(hRoot, hParent, hNew, class uint32, params []byte) (uint32, uint32, error) {
	if !s.usePtrEsc {
		pkt := buildRmAllocInlinePacket(hRoot, hParent, hNew, class, params)
		if err := s.tr.escape(pkt); err != nil {
			return 0, 0, err
		}
		outHandle, st, escRes, err := parseRmAllocInlinePacket(pkt, params)
		if err != nil {
			return 0, 0, err
		}
		if escRes < 1 {
			return 0, 0, fmt.Errorf("RM_ALLOC_INLINE rejected (escResult=%d)", escRes)
		}
		if outHandle == 0 && class == nv01RootClient && len(params) >= 4 {
			outHandle = binary.LittleEndian.Uint32(params[0:4])
		}
		return outHandle, st, nil
	}
	var ptr uint64
	if len(params) > 0 {
		ptr = uint64(uintptr(unsafe.Pointer(&params[0])))
	}
	pkt := buildRmAlloc21Packet(hRoot, hParent, hNew, class, ptr)
	err := s.tr.escape(pkt)
	runtime.KeepAlive(params)
	if err != nil {
		return 0, 0, err
	}
	outHandle, st, escRes, err := parseRmAlloc21Packet(pkt)
	if err != nil {
		return 0, 0, err
	}
	if escRes < 1 {
		return 0, 0, fmt.Errorf("RM_ALLOC_NVOS21 rejected (escResult=%d)", escRes)
	}
	if outHandle == 0 && class == nv01RootClient && len(params) >= 4 {
		outHandle = binary.LittleEndian.Uint32(params[0:4])
	}
	return outHandle, st, nil
}

func (s *rmSession) control(hObject, cmd uint32, params []byte) (uint32, error) {
	if !s.usePtrEsc {
		pkt := buildRmControlInlinePacket(s.hClient, hObject, cmd, params)
		if err := s.tr.escape(pkt); err != nil {
			return 0, err
		}
		st, escRes, err := parseRmControlInlinePacket(pkt, params)
		if err != nil {
			return 0, err
		}
		if escRes < 1 {
			return 0, fmt.Errorf("RM_CONTROL_INLINE(0x%x) rejected (escResult=%d)", cmd, escRes)
		}
		return st, nil
	}
	var ptr uint64
	if len(params) > 0 {
		ptr = uint64(uintptr(unsafe.Pointer(&params[0])))
	}
	pkt := buildRmControl54Packet(s.hClient, hObject, cmd, ptr, uint32(len(params)))
	err := s.tr.escape(pkt)
	runtime.KeepAlive(params)
	if err != nil {
		return 0, err
	}
	st, escRes, err := parseRmControl54Packet(pkt)
	if err != nil {
		return 0, err
	}
	if escRes < 1 {
		return 0, fmt.Errorf("RM_CONTROL(0x%x) rejected (escResult=%d)", cmd, escRes)
	}
	return st, nil
}

func (s *rmSession) free(hParent, hObj uint32) {
	if s.hClient == 0 || hObj == 0 {
		return
	}
	pkt := buildRmFreePacket(s.hClient, hParent, hObj)
	_ = s.tr.escape(pkt)
}

func openRmSession(tr rmTransport, allowPtrFallback bool) (*rmSession, error) {
	s := &rmSession{tr: tr}
	rootParams := make([]byte, 4)
	hClient, st, err := s.alloc(0, 0, 0, nv01RootClient, rootParams)
	if err != nil && allowPtrFallback {
		s.usePtrEsc = true
		clear(rootParams)
		hClient, st, err = s.alloc(0, 0, 0, nv01RootClient, rootParams)
	}
	if err != nil {
		return nil, err
	}
	if st != 0 || hClient == 0 {
		return nil, fmt.Errorf("NV01_ROOT_CLIENT alloc failed: status=0x%x hClient=0x%x", st, hClient)
	}
	s.hClient = hClient
	return s, nil
}

func enumD3DKMTAdapters() ([]uint32, error) {
	if err := procD3DKMTEnumAdapters2.Find(); err != nil {
		return nil, err
	}
	var q d3dkmtEnumAdapters2
	r, _, _ := procD3DKMTEnumAdapters2.Call(uintptr(unsafe.Pointer(&q)))
	if int32(r) < 0 {
		return nil, fmt.Errorf("D3DKMTEnumAdapters2(count) failed: NTSTATUS=0x%08x", uint32(r))
	}
	if q.NumAdapters == 0 {
		return nil, nil
	}
	infos := make([]d3dkmtAdapterInfo, q.NumAdapters)
	q.PAdapters = uintptr(unsafe.Pointer(&infos[0]))
	r, _, _ = procD3DKMTEnumAdapters2.Call(uintptr(unsafe.Pointer(&q)))
	runtime.KeepAlive(infos)
	if int32(r) < 0 {
		return nil, fmt.Errorf("D3DKMTEnumAdapters2(list) failed: NTSTATUS=0x%08x", uint32(r))
	}
	handles := make([]uint32, 0, q.NumAdapters)
	for i := uint32(0); i < q.NumAdapters && int(i) < len(infos); i++ {
		if infos[i].HAdapter != 0 {
			handles = append(handles, infos[i].HAdapter)
		}
	}
	return handles, nil
}

func closeD3DKMTAdapters(handles []uint32) {
	for _, h := range handles {
		req := d3dkmtCloseAdapter{HAdapter: h}
		_, _, _ = procD3DKMTCloseAdapter.Call(uintptr(unsafe.Pointer(&req)))
	}
}

func openNvAdminDevice() (windows.Handle, []uint32, error) {
	path, err := windows.UTF16PtrFromString(`\\.\NvAdminDevice`)
	if err != nil {
		return windows.InvalidHandle, nil, err
	}
	h, err := windows.CreateFile(
		path,
		windows.GENERIC_READ|windows.GENERIC_WRITE,
		windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE,
		nil,
		windows.OPEN_EXISTING,
		0,
		0,
	)
	if err != nil {
		return windows.InvalidHandle, nil, err
	}
	seen := make(map[uint32]bool)
	var ids []uint32
	for _, mode := range []uint32{nvAdminModeWDDM, nvAdminModeTCC} {
		buf := buildNvAdminEnumAdapters(mode)
		var returned uint32
		if ioErr := windows.DeviceIoControl(
			h, ioctlNvAdminEnumAdapters,
			&buf[0], uint32(len(buf)),
			&buf[0], uint32(len(buf)),
			&returned, nil,
		); ioErr != nil {
			continue
		}
		parsed, pErr := parseNvAdminEnumAdapters(buf)
		if pErr != nil {
			continue
		}
		for _, id := range parsed {
			if id != 0 && !seen[id] {
				seen[id] = true
				ids = append(ids, id)
			}
		}
	}
	if len(ids) == 0 {
		_ = windows.CloseHandle(h)
		return windows.InvalidHandle, nil, errors.New("NvAdminDevice reported 0 adapters")
	}
	return h, ids, nil
}

// TrainPCIeRM trains the link to target (2 or 3) through the NVIDIA RM
// escape NV2080_CTRL_CMD_BUS_SET_PCIE_SPEED (Gen2, then Gen3), the same
// driver-coordinated training the CMP 40HX Windows installer uses. Plain
// config-space retrain pulses do not train Gen3 on TU102 (verified on
// hardware: pulses and Link Disable both stay at Gen1/Gen2), and the RM
// request itself is rejected with 0x56 unless the GPU is forced to P8
// first (see ForcePstateP8) — both verified 2026-12-27 on a CMP 50HX
// with driver 616.92: SET(2)->Gen2, SET(3)->Gen3 x16, LNKSTA=0x1103.
// Returns true when the negotiated link reached the target generation.
func TrainPCIeRM(gpuBDF uint32, target uint32) bool {
	if target != 2 && target != 3 {
		return false
	}
	trained := false
	runSession := func(s *rmSession) {
		defer s.free(s.hClient, s.hClient)
		attachedBuf := make([]byte, 128)
		st, err := s.control(s.hClient, nv0000CtrlGpuGetAttachedIDs, attachedBuf)
		if err != nil {
			fmt.Printf("[RM] %s attached-ids failed: %v\n", s.tr.name(), err)
			return
		}
		ids := parseAttachedIDsParams(attachedBuf)
		if st != 0 || len(ids) == 0 {
			_, _ = s.control(s.hClient, nv0000CtrlGpuAttachIDs, buildAttachAllIDsParams())
			clear(attachedBuf)
			st, err = s.control(s.hClient, nv0000CtrlGpuGetAttachedIDs, attachedBuf)
			if err != nil || st != 0 {
				fmt.Printf("[RM] %s attach failed: st=0x%x err=%v\n", s.tr.name(), st, err)
				return
			}
			ids = parseAttachedIDsParams(attachedBuf)
		}
		for idx, gpuID := range ids {
			pciBuf := buildGetPciInfoParams(gpuID)
			var domain uint32
			var bus, slot uint16
			if pst, perr := s.control(s.hClient, nv0000CtrlGpuGetPciInfo, pciBuf); perr == nil && pst == 0 {
				domain, bus, slot, _ = parseGetPciInfoParams(pciBuf)
			}
			infoBDF := (uint32(bus) << 8) | (uint32(slot) << 3)
			if domain != 0 || (infoBDF&^7) != (gpuBDF&^7) {
				continue
			}
			idInfoBuf := buildGetIDInfoParams(gpuID)
			idSt, idErr := s.control(s.hClient, nv0000CtrlGpuGetIDInfo, idInfoBuf)
			if idErr != nil || idSt != 0 {
				fmt.Printf("[RM] gpu %d idinfo st=0x%x err=%v\n", idx, idSt, idErr)
				continue
			}
			devInst, subInst, _ := parseGetIDInfoParams(idInfoBuf)
			hDev := uint32(0x10000001 + idx)
			hSub := uint32(0x20000001 + idx)
			if _, allocSt, allocErr := s.alloc(s.hClient, s.hClient, hDev, nv01Device0, buildNv0080AllocParams(devInst, s.hClient)); allocErr != nil || allocSt != 0 {
				continue
			}
			if _, allocSt, allocErr := s.alloc(s.hClient, hDev, hSub, nv20Subdevice0, buildNv2080AllocParams(subInst)); allocErr != nil || allocSt != 0 {
				s.free(s.hClient, hDev)
				continue
			}
			func() {
				defer s.free(hDev, hSub)
				defer s.free(s.hClient, hDev)
				devPciBuf := make([]byte, 16)
				st, err := s.control(hSub, nv2080CtrlBusGetPciInfo, devPciBuf)
				if err != nil || st != 0 {
					return
				}
				if binary.LittleEndian.Uint32(devPciBuf[0:4]) != 0x1E0910DE {
					return
				}
				readLink := func() (RmLinkInfo, bool) {
					buf := buildBusGetInfoV2Params()
					st, err := s.control(hSub, nv2080CtrlBusGetInfoV2, buf)
					if err != nil || st != 0 {
						return RmLinkInfo{}, false
					}
					l, perr := parseBusGetInfoV2Params(buf)
					return l, perr == nil
				}
				link, ok := readLink()
				if !ok {
					fmt.Println("[RM] link readback unavailable, no speed request sent")
					return
				}
				fmt.Printf("[RM] %s before cur=Gen%d x%d max=Gen%d cap=Gen%d\n",
					s.tr.name(), link.CurSpeed, link.CurWidth, link.MaxSpeed, link.CapGen)
				if link.CurSpeed >= target {
					trained = true
					return
				}
				if link.MaxSpeed < target && link.CapGen < target {
					fmt.Printf("[RM] GPU does not advertise Gen%d (max=Gen%d cap=Gen%d), no request sent\n", target, link.MaxSpeed, link.CapGen)
					return
				}
				for speed := link.CurSpeed + 1; speed <= target; speed++ {
					var st uint32
					for attempt := 0; ; attempt++ {
						var serr error
						st, serr = s.control(hSub, nv2080CtrlBusSetPcieSpeed, buildSetPcieSpeedParams(speed))
						fmt.Printf("[RM] SET_PCIE_SPEED(%d) attempt %d -> 0x%x err=%v\n", speed, attempt, st, serr)
						if serr != nil || st == 0 {
							break
						}
						if st == 0x0F || st == 0x10 || st == 0x40 {
							fmt.Printf("[RM] SET_PCIE_SPEED(%d) serious RM status 0x%x (GPU lost/reset) - aborting\n", speed, st)
							return
						}
						fresh, rok := readLink()
						if !rok || !retryPcieSpeed(st, fresh) || attempt >= 15 {
							break
						}
						time.Sleep(time.Second)
					}
					if speed == 2 {
						time.Sleep(200 * time.Millisecond)
					}
					after, rok := readLink()
					if !rok {
						fmt.Printf("[RM] link unavailable after SET_PCIE_SPEED(%d)\n", speed)
						return
					}
					fmt.Printf("[RM] after SET(%d): cur=Gen%d x%d max=Gen%d cap=Gen%d\n", speed, after.CurSpeed, after.CurWidth, after.MaxSpeed, after.CapGen)
					if after.CurSpeed >= target {
						trained = true
						return
					}
					if after.CurSpeed < speed {
						fmt.Printf("[RM] link stayed below Gen%d after request - aborting RM training\n", speed)
						return
					}
					link = after
				}
			}()
			if trained {
				return
			}
		}
	}
	if h, adapterIDs, err := openNvAdminDevice(); err == nil {
		defer windows.CloseHandle(h)
		for _, id := range adapterIDs {
			tr := &nvAdminTransport{handle: h, adapterID: id}
			s, sErr := openRmSession(tr, true)
			if sErr != nil {
				fmt.Printf("[RM] %s session failed: %v\n", tr.name(), sErr)
				continue
			}
			runSession(s)
			if trained {
				return trained
			}
		}
	} else {
		fmt.Printf("[RM] NvAdminDevice unavailable: %v\n", err)
	}
	if handles, err := enumD3DKMTAdapters(); err == nil {
		defer closeD3DKMTAdapters(handles)
		for _, ha := range handles {
			tr := &d3dkmtTransport{hAdapter: ha}
			s, sErr := openRmSession(tr, false)
			if sErr != nil {
				continue
			}
			runSession(s)
			if trained {
				return trained
			}
		}
	}
	return trained
}
