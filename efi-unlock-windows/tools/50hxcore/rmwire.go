package hxcore

import (
	"encoding/binary"
	"errors"
	"fmt"
	"strings"
)

// Windows NVIDIA RM escape envelope constants (nvlddmkm.sys / nvos.h).
const (
	nvlEscSignature       uint32 = 0x4E564441 // "NVDA"
	nvlEscVersion12       uint32 = 0x00010002 // v1.2
	nvlEscClientSignature uint32 = 0x4E562A2A // "NV**"
	nvlEscHeaderBytes            = 0x30
	nvAdminHeaderBytes           = 0x0C

	ioctlNvAdminEnumAdapters uint32 = 0x08DE0004
	ioctlNvAdminEscape       uint32 = 0x08DE0008

	nvAdminModeWDDM uint32 = 1
	nvAdminModeTCC  uint32 = 2

	escRmAllocNVOS21   uint32 = 0x05000003
	escRmFree          uint32 = 0x0500000C
	escRmControl       uint32 = 0x05000024
	escRmAllocInline   uint32 = 0x0500002A // NVOS62_PARAMETERS + inline params
	escRmControlInline uint32 = 0x0500002B // NVOS63_PARAMETERS + inline params

	rmAllocInlineHeaderBytes   = 24
	rmControlInlineHeaderBytes = 20
	rmAlloc21Bytes             = 32
	rmControl54Bytes           = 32
	rmFreeBytes                = 16

	nv01RootClient         uint32 = 0x00000041
	nv01Device0            uint32 = 0x00000080
	nv20Subdevice0         uint32 = 0x00002080
	cmp40PciDevID          uint32 = 0x1F0B10DE
	cmp40SwappedDevID2060S uint32 = 0x1F0610DE
	cmp40SwappedDevID2070  uint32 = 0x1F0710DE
	rmInvalidGpuID         uint32 = 0xFFFFFFFF
	rmAttachAllIDs         uint32 = 0x0000FFFF
	rmMaxGpuIDs                   = 32
	rmBusInfoMaxLen               = 0x34
	rmMaxPciBars                  = 8
	rmPciBarInfoSize              = 24

	nv0000CtrlGpuGetAttachedIDs uint32 = 0x00000201
	nv0000CtrlGpuGetIDInfo      uint32 = 0x00000202
	nv0000CtrlGpuAttachIDs      uint32 = 0x00000215
	nv0000CtrlGpuGetPciInfo     uint32 = 0x0000021B
	nv2080CtrlBusGetPciInfo     uint32 = 0x20801801
	nv2080CtrlBusGetPciBarInfo  uint32 = 0x20801803
	nv2080CtrlBusSetPcieSpeed   uint32 = 0x20801805
	nv2080CtrlBusGetInfoV2      uint32 = 0x20801823

	busInfoIdxPcieGpuLinkCaps       uint32 = 0x00000003
	busInfoIdxPcieGpuLinkCtrlStatus uint32 = 0x00000007
	busInfoIdxPcieGenInfo           uint32 = 0x0000002D

	// NV_STATUS values from NVIDIA nvstatuscodes.h.
	nvErrBusyRetry    uint32 = 0x00000003
	nvErrNotReady     uint32 = 0x00000055
	nvErrNotSupported uint32 = 0x00000056
	nvErrStateInUse   uint32 = 0x00000063
	nvErrGPULost      uint32 = 0x0000000F
	nvErrGPUReset     uint32 = 0x00000010
	nvErrInvalidState uint32 = 0x00000040

	gen3DefaultRetries      = 15
	gen3DefaultRetryDelayMs = 1000
)

func retryPcieSpeed(st uint32, link RmLinkInfo) bool {
	// RM may briefly report unsupported during startup. An explicit
	// SPEED_CHANGES_DISABLED flag makes repeating that request futile.
	if st == nvErrNotSupported {
		return !link.SpeedChangesDisabled
	}
	return st == nvErrNotReady || st == nvErrBusyRetry || st == nvErrStateInUse
}

func writeNvlEscapeHeader(buf []byte, escapeID uint32) {
	clear(buf[:nvlEscHeaderBytes])
	binary.LittleEndian.PutUint32(buf[0x00:0x04], nvlEscSignature)
	binary.LittleEndian.PutUint32(buf[0x04:0x08], nvlEscVersion12)
	binary.LittleEndian.PutUint32(buf[0x08:0x0C], uint32(len(buf)))
	binary.LittleEndian.PutUint32(buf[0x0C:0x10], nvlEscClientSignature)
	binary.LittleEndian.PutUint32(buf[0x10:0x14], escapeID)
}

func readNvlEscapeResult(buf []byte) int32 {
	if len(buf) < nvlEscHeaderBytes {
		return -1
	}
	return int32(binary.LittleEndian.Uint32(buf[0x2C:0x30]))
}

func buildNvAdminEnumAdapters(mode uint32) []byte {
	buf := make([]byte, 0x88)
	binary.LittleEndian.PutUint32(buf[0x00:0x04], mode)
	return buf
}

func parseNvAdminEnumAdapters(buf []byte) ([]uint32, error) {
	if len(buf) < 0x88 {
		return nil, errors.New("short NvAdminEnumAdapters buffer")
	}
	count := binary.LittleEndian.Uint32(buf[0x04:0x08])
	if count > 32 {
		count = 32
	}
	ids := make([]uint32, 0, count)
	for i := uint32(0); i < count; i++ {
		off := 0x08 + i*4
		ids = append(ids, binary.LittleEndian.Uint32(buf[off:off+4]))
	}
	return ids, nil
}

func wrapNvAdminEscape(adapterID uint32, escape []byte) []byte {
	buf := make([]byte, nvAdminHeaderBytes+len(escape))
	binary.LittleEndian.PutUint32(buf[0x00:0x04], adapterID)
	binary.LittleEndian.PutUint32(buf[0x04:0x08], 0)
	binary.LittleEndian.PutUint32(buf[0x08:0x0C], uint32(len(escape)))
	copy(buf[nvAdminHeaderBytes:], escape)
	return buf
}

func buildRmAllocInlinePacket(hRoot, hParent, hNew, class uint32, params []byte) []byte {
	buf := make([]byte, nvlEscHeaderBytes+rmAllocInlineHeaderBytes+len(params))
	writeNvlEscapeHeader(buf, escRmAllocInline)
	p := buf[nvlEscHeaderBytes:]
	binary.LittleEndian.PutUint32(p[0x00:0x04], hRoot)
	binary.LittleEndian.PutUint32(p[0x04:0x08], hParent)
	binary.LittleEndian.PutUint32(p[0x08:0x0C], hNew)
	binary.LittleEndian.PutUint32(p[0x0C:0x10], class)
	binary.LittleEndian.PutUint32(p[0x10:0x14], uint32(len(params)))
	binary.LittleEndian.PutUint32(p[0x14:0x18], 0)
	copy(p[rmAllocInlineHeaderBytes:], params)
	return buf
}

func parseRmAllocInlinePacket(buf []byte, paramsOut []byte) (hNew uint32, status uint32, escResult int32, err error) {
	need := nvlEscHeaderBytes + rmAllocInlineHeaderBytes + len(paramsOut)
	if len(buf) < need {
		return 0, 0, -1, fmt.Errorf("short RM_ALLOC_INLINE reply: %d < %d", len(buf), need)
	}
	escResult = readNvlEscapeResult(buf)
	p := buf[nvlEscHeaderBytes:]
	hNew = binary.LittleEndian.Uint32(p[0x08:0x0C])
	status = binary.LittleEndian.Uint32(p[0x14:0x18])
	copy(paramsOut, p[rmAllocInlineHeaderBytes:rmAllocInlineHeaderBytes+len(paramsOut)])
	return hNew, status, escResult, nil
}

func buildRmControlInlinePacket(hClient, hObject, cmd uint32, params []byte) []byte {
	buf := make([]byte, nvlEscHeaderBytes+rmControlInlineHeaderBytes+len(params))
	writeNvlEscapeHeader(buf, escRmControlInline)
	p := buf[nvlEscHeaderBytes:]
	binary.LittleEndian.PutUint32(p[0x00:0x04], hClient)
	binary.LittleEndian.PutUint32(p[0x04:0x08], hObject)
	binary.LittleEndian.PutUint32(p[0x08:0x0C], cmd)
	binary.LittleEndian.PutUint32(p[0x0C:0x10], uint32(len(params)))
	binary.LittleEndian.PutUint32(p[0x10:0x14], 0)
	copy(p[rmControlInlineHeaderBytes:], params)
	return buf
}

func parseRmControlInlinePacket(buf []byte, paramsOut []byte) (status uint32, escResult int32, err error) {
	need := nvlEscHeaderBytes + rmControlInlineHeaderBytes + len(paramsOut)
	if len(buf) < need {
		return 0, -1, fmt.Errorf("short RM_CONTROL_INLINE reply: %d < %d", len(buf), need)
	}
	escResult = readNvlEscapeResult(buf)
	p := buf[nvlEscHeaderBytes:]
	status = binary.LittleEndian.Uint32(p[0x10:0x14])
	copy(paramsOut, p[rmControlInlineHeaderBytes:rmControlInlineHeaderBytes+len(paramsOut)])
	return status, escResult, nil
}

func buildRmAlloc21Packet(hRoot, hParent, hNew, class uint32, paramsPtr uint64) []byte {
	buf := make([]byte, nvlEscHeaderBytes+rmAlloc21Bytes)
	writeNvlEscapeHeader(buf, escRmAllocNVOS21)
	p := buf[nvlEscHeaderBytes:]
	binary.LittleEndian.PutUint32(p[0x00:0x04], hRoot)
	binary.LittleEndian.PutUint32(p[0x04:0x08], hParent)
	binary.LittleEndian.PutUint32(p[0x08:0x0C], hNew)
	binary.LittleEndian.PutUint32(p[0x0C:0x10], class)
	binary.LittleEndian.PutUint64(p[0x10:0x18], paramsPtr)
	binary.LittleEndian.PutUint32(p[0x18:0x1C], 0)
	binary.LittleEndian.PutUint32(p[0x1C:0x20], 0)
	return buf
}

func parseRmAlloc21Packet(buf []byte) (hNew uint32, status uint32, escResult int32, err error) {
	need := nvlEscHeaderBytes + rmAlloc21Bytes
	if len(buf) < need {
		return 0, 0, -1, fmt.Errorf("short RM_ALLOC_NVOS21 reply: %d < %d", len(buf), need)
	}
	escResult = readNvlEscapeResult(buf)
	p := buf[nvlEscHeaderBytes:]
	hNew = binary.LittleEndian.Uint32(p[0x08:0x0C])
	status = binary.LittleEndian.Uint32(p[0x18:0x1C])
	return hNew, status, escResult, nil
}

func buildRmControl54Packet(hClient, hObject, cmd uint32, paramsPtr uint64, paramsSize uint32) []byte {
	buf := make([]byte, nvlEscHeaderBytes+rmControl54Bytes)
	writeNvlEscapeHeader(buf, escRmControl)
	p := buf[nvlEscHeaderBytes:]
	binary.LittleEndian.PutUint32(p[0x00:0x04], hClient)
	binary.LittleEndian.PutUint32(p[0x04:0x08], hObject)
	binary.LittleEndian.PutUint32(p[0x08:0x0C], cmd)
	binary.LittleEndian.PutUint32(p[0x0C:0x10], 0)
	binary.LittleEndian.PutUint64(p[0x10:0x18], paramsPtr)
	binary.LittleEndian.PutUint32(p[0x18:0x1C], paramsSize)
	binary.LittleEndian.PutUint32(p[0x1C:0x20], 0)
	return buf
}

func parseRmControl54Packet(buf []byte) (status uint32, escResult int32, err error) {
	need := nvlEscHeaderBytes + rmControl54Bytes
	if len(buf) < need {
		return 0, -1, fmt.Errorf("short RM_CONTROL reply: %d < %d", len(buf), need)
	}
	escResult = readNvlEscapeResult(buf)
	p := buf[nvlEscHeaderBytes:]
	status = binary.LittleEndian.Uint32(p[0x1C:0x20])
	return status, escResult, nil
}

func buildRmFreePacket(hRoot, hParent, hObjectOld uint32) []byte {
	buf := make([]byte, nvlEscHeaderBytes+rmFreeBytes)
	writeNvlEscapeHeader(buf, escRmFree)
	p := buf[nvlEscHeaderBytes:]
	binary.LittleEndian.PutUint32(p[0x00:0x04], hRoot)
	binary.LittleEndian.PutUint32(p[0x04:0x08], hParent)
	binary.LittleEndian.PutUint32(p[0x08:0x0C], hObjectOld)
	binary.LittleEndian.PutUint32(p[0x0C:0x10], 0)
	return buf
}

func buildAttachAllIDsParams() []byte {
	buf := make([]byte, 132)
	binary.LittleEndian.PutUint32(buf[0:4], rmAttachAllIDs)
	binary.LittleEndian.PutUint32(buf[4:8], rmInvalidGpuID)
	return buf
}

func parseAttachedIDsParams(buf []byte) []uint32 {
	var ids []uint32
	for i := 0; i < rmMaxGpuIDs && (i+1)*4 <= len(buf); i++ {
		id := binary.LittleEndian.Uint32(buf[i*4 : i*4+4])
		if id == rmInvalidGpuID || id == 0 {
			break
		}
		ids = append(ids, id)
	}
	return ids
}

func buildGetIDInfoParams(gpuID uint32) []byte {
	buf := make([]byte, 40)
	binary.LittleEndian.PutUint32(buf[0:4], gpuID)
	return buf
}

func parseGetIDInfoParams(buf []byte) (deviceInstance, subdeviceInstance uint32, err error) {
	if len(buf) < 40 {
		return 0, 0, errors.New("short GET_ID_INFO buffer")
	}
	return binary.LittleEndian.Uint32(buf[8:12]), binary.LittleEndian.Uint32(buf[12:16]), nil
}

func buildGetPciInfoParams(gpuID uint32) []byte {
	buf := make([]byte, 12)
	binary.LittleEndian.PutUint32(buf[0:4], gpuID)
	return buf
}

func parseGetPciInfoParams(buf []byte) (domain uint32, bus, slot uint16, err error) {
	if len(buf) < 12 {
		return 0, 0, 0, errors.New("short GET_PCI_INFO buffer")
	}
	return binary.LittleEndian.Uint32(buf[4:8]),
		binary.LittleEndian.Uint16(buf[8:10]),
		binary.LittleEndian.Uint16(buf[10:12]),
		nil
}

func buildNv0080AllocParams(deviceID, hClientShare uint32) []byte {
	buf := make([]byte, 56)
	binary.LittleEndian.PutUint32(buf[0:4], deviceID)
	binary.LittleEndian.PutUint32(buf[4:8], hClientShare)
	return buf
}

func buildNv2080AllocParams(subdeviceID uint32) []byte {
	buf := make([]byte, 4)
	binary.LittleEndian.PutUint32(buf[0:4], subdeviceID)
	return buf
}

func buildSetPcieSpeedParams(speed uint32) []byte {
	buf := make([]byte, 4)
	binary.LittleEndian.PutUint32(buf[0:4], speed)
	return buf
}

// RmLinkInfo describes PCIe capabilities and live negotiated link speed/width from RM.
type RmLinkInfo struct {
	MaxSpeed             uint32
	MaxWidth             uint32
	CurSpeed             uint32
	CurWidth             uint32
	CapGen               uint32
	CurrGen              uint32
	GpuGen               uint32
	SpeedChangesDisabled bool
}

// MissingGen3 distinguishes a reported Gen1/2 limit from an unreadable link.
// Either RM capability field can establish support, as can the live speed.
func (link RmLinkInfo) MissingGen3() bool {
	return !Gen3Reached(link.CurSpeed) && (link.MaxSpeed != 0 || link.CapGen != 0) &&
		link.MaxSpeed < 3 && link.CapGen < 3
}

// GenInfoString keeps RM's PCIe policy separate from negotiated link speed.
func (link RmLinkInfo) GenInfoString() string {
	if link.CapGen == 0 {
		return "genInfo unavailable"
	}
	return fmt.Sprintf("genInfo cap=Gen%d cur=Gen%d gpu=Gen%d speedChangesDisabled=%t",
		link.CapGen, link.CurrGen, link.GpuGen, link.SpeedChangesDisabled)
}

func pcieSpeedError(bdf string, target, status uint32, link RmLinkInfo) error {
	switch status {
	case nvErrGPULost, nvErrGPUReset, nvErrInvalidState:
		name := map[uint32]string{nvErrGPULost: "NV_ERR_GPU_IS_LOST", nvErrGPUReset: "NV_ERR_GPU_IN_FULLCHIP_RESET", nvErrInvalidState: "NV_ERR_INVALID_STATE"}[status]
		return fmt.Errorf("GPU %s SET_PCIE_SPEED(%d) failed: status=0x%x (%s, %s)", bdf, target, status, name, link.GenInfoString())
	case nvErrNotSupported:
		return fmt.Errorf("GPU %s SET_PCIE_SPEED(%d) failed: status=0x%x (NV_ERR_NOT_SUPPORTED, %s). Check the negotiated speed under load and save -gen3-status. RM refusal alone does not establish link speed",
			bdf, target, status, link.GenInfoString())
	}
	return fmt.Errorf("GPU %s SET_PCIE_SPEED(%d) failed: status=0x%x", bdf, target, status)
}

// LastGen3Unsupported recognizes both the original task log and the version
// with RM policy details. Match a complete status code and the exact device.
func LastGen3Unsupported(status, bdf string) bool {
	for _, line := range strings.Split(status, "\n") {
		line = strings.TrimSpace(line)
		for _, target := range []int{2, 3} {
			failure := fmt.Sprintf("FAILED: GPU %s SET_PCIE_SPEED(%d) failed: status=0x%x",
				bdf, target, nvErrNotSupported)
			if line == failure || strings.HasPrefix(line, failure+" ") {
				return true
			}
		}
	}
	return false
}

func buildBusGetInfoV2Params() []byte {
	buf := make([]byte, 4+rmBusInfoMaxLen*8)
	binary.LittleEndian.PutUint32(buf[0:4], 3)
	binary.LittleEndian.PutUint32(buf[4:8], busInfoIdxPcieGpuLinkCaps)
	binary.LittleEndian.PutUint32(buf[12:16], busInfoIdxPcieGpuLinkCtrlStatus)
	binary.LittleEndian.PutUint32(buf[20:24], busInfoIdxPcieGenInfo)
	return buf
}

func parseBusGetInfoV2Params(buf []byte) (RmLinkInfo, error) {
	if len(buf) < 4+3*8 {
		return RmLinkInfo{}, errors.New("short BUS_GET_INFO_V2 buffer")
	}
	caps := binary.LittleEndian.Uint32(buf[8:12])
	sta := binary.LittleEndian.Uint32(buf[16:20])
	gen := binary.LittleEndian.Uint32(buf[24:28])
	return RmLinkInfo{
		MaxSpeed:             caps & 0xF,
		MaxWidth:             (caps >> 4) & 0x3F,
		CurSpeed:             (sta >> 16) & 0xF,
		CurWidth:             (sta >> 20) & 0x3F,
		CapGen:               ((gen >> 12) & 0xF) + 1,
		CurrGen:              ((gen >> 16) & 0xF) + 1,
		GpuGen:               ((gen >> 20) & 0xF) + 1,
		SpeedChangesDisabled: gen&(1<<24) != 0,
	}, nil
}

// NV2080_CTRL_BUS_GET_PCI_BAR_INFO_PARAMS:
// +0x00 pciBarCount (u32), +0x04 pad (u32), +0x08 pciBarInfo[8] (24 bytes each).
func buildBusGetPciBarInfoParams() []byte {
	return make([]byte, 8+rmMaxPciBars*rmPciBarInfoSize)
}

// parseBusGetPciBarInfoBar1MiB extracts BAR1 size in MiB from BUS_GET_PCI_BAR_INFO.
func parseBusGetPciBarInfoBar1MiB(buf []byte) (uint32, bool) {
	if len(buf) < 8+2*rmPciBarInfoSize {
		return 0, false
	}
	count := binary.LittleEndian.Uint32(buf[0:4])
	if count < 2 {
		return 0, false
	}
	// BAR1 is entry index 1: offset 8 + 24 = 32.
	off := 8 + rmPciBarInfoSize
	barSizeMiB := binary.LittleEndian.Uint32(buf[off+4 : off+8])
	barSizeBytes := binary.LittleEndian.Uint64(buf[off+8 : off+16])
	if barSizeBytes >= (1 << 20) {
		return uint32(barSizeBytes >> 20), true
	}
	if barSizeMiB > 0 {
		return barSizeMiB, true
	}
	return 0, false
}

// Gen3Reached reports whether PCIe Gen3 (8.0 GT/s) or faster is active.
func Gen3Reached(speed uint32) bool { return speed >= 3 && speed <= 6 }

// Gen2Reached reports whether PCIe Gen2 (5.0 GT/s) or faster is active.
func Gen2Reached(speed uint32) bool { return speed >= 2 && speed <= 6 }

// PcieLinkStatusString maps observed link speed and capability into a stable JSON enum.
func PcieLinkStatusString(speed, maxSpeed uint32) string {
	switch {
	case Gen3Reached(speed):
		return "gen3_reached"
	case Gen2Reached(speed):
		return "gen2_reached"
	case speed == 1 && Gen3Reached(maxSpeed):
		return "gen1_gen3_capable"
	case speed == 1:
		return "gen1"
	default:
		return "unknown"
	}
}
