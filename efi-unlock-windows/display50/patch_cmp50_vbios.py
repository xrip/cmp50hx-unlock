#!/usr/bin/env python3
"""Prepare a software VBIOS override for the NVIDIA-reference CMP 50HX
(10de:1e09, subsystem 10de:1554) enabling one display connector.

Modelled on Cyridd/cmpunlocker v3.2.1 V19 (windows/display/patch_vbios.py,
MIT) for the ASUS CMP 40HX, adapted to the TU102 CMP 50HX stock BIOS
(90.02.60.00.1A, PROM dump) with display values transplanted from a
retail PG150-C03 RTX 2080 Ti BIOS (MSI NV371MH.106, MS-V371). The DCB /
connector / GPIO formats are the common Turing v4.1 layouts; every
transplanted value below was parsed out of that donor BIOS.

Input is the 1 MiB PROM dump produced by the unlock EFI's VBIOS dump
(\50hx_vbios.bin, legacy image at offset 0). Output is the same dump
patched in the legacy image only. Intended use is the Windows driver
software override (registry `vbios` REG_BINARY, loaded by the patched
driver stack) — NEVER flash the output to SPI.

Patches (all asserted against the exact stock bytes, fail-closed):
  1. BIT 'd' (DP script) root pointer  -> CMP stock DP script at 0x6835
  2. BIT 'U' (TMDS script) root pointer -> CMP stock TMDS script at 0x4F51
  3. DP script header byte [+11] 0x19 -> 0x28 (donor value)
  4. DP_INFO levels table (120 B gutted placeholder) -> donor levels
  5. DCB count 0 -> 1; entry[0] <- donor entry for the chosen IFP;
     entries[1..15] <- unused placeholder (0x0000000F, 0)
  6. Connector table count 0 -> 1; entry[0] <- donor connector word
  7. The chosen HPD GPIO entry <- donor bytes
  8. Legacy-image checksum byte (last image byte) fixed so sum8 == 0

DP before_link_training / before_link_speed immediates are patched
from the donor diff (envytools nvbios disassembly, donor sub 0x5c77 vs
CMP sub 0x5d33; the second/third before_lt callees are byte-identical).
Not yet patched: TMDS PLL/drive immediates, SOR_SEQ, HUBCLK/DISPCLK
P-state curves (TU106 V19 sections 4/6 analogues).

Usage:
  patch_cmp50_vbios.py -i dump.bin -o override.bin [--ifp d|e|c|a]
  patch_cmp50_vbios.py --verify override.bin
"""
import argparse
import hashlib
import struct
import sys
from pathlib import Path

# Stock CMP 50HX PROM dump (90.02.60.00.1A) as captured from the test
# card (EFI VBIOS dump at BAR0+0x300000). Layout assertions below pin
# every patched byte; a different stock dump is refused.
STOCK_SHA256 = "3df5785fb0ea4cd852e435cab53d964635117f46235f25ea386558ed001c3dd8"
DUMP_LEN = 0x100000
LEGACY_SIZE = 0xF800

# BIT token pointer locations (from this BIOS's BIT token records).
BIT_D_PTR = 0x3E1       # u16 word: DP script offset (stock 0)
BIT_U_REC = 0x3CE       # TMDS record: u16 ptr + 3 flag bytes (stock ptr 0)
DP_SCRIPT = 0x6835      # CMP stock DP script root (sig 42 0d 02)
TMDS_SCRIPT = 0x4F51    # CMP stock TMDS script root (sig 22 05 02)
DP_HDR_BYTE = DP_SCRIPT + 11
DP_LEVELS_OFF = 0x6850
DP_LEVELS_LEN = 120

STOCK_DP_LEVELS = bytes.fromhex(
    "140022190a331e14442b28661e0033250f442f21662800443214663c0066"
    "140022190a331e14442b28661e0033250f442f21662800443214663c0066"
    "140022190a331e14442b28661e0033250f442f21662800443214663c0066"
    "0f00221609331d0e44271266170033210944270e661f0044270966270066"
)
# Donor (MSI RTX 2080 Ti PG150) calibrated levels; byte-identical to the
# TU106 levels of Cyridd's V19 profile.
DONOR_DP_LEVELS = bytes.fromhex(
    "1501021b0b032116042b29061e0103230e042d1e06280104301306350106"
    "1400021909031f13042924061d0003220c042919062600042d1006330006"
    "0b00020f0603130e041818040e0002120703160f04120003160904170004"
    "0f0022170a331e0f44271266170033210944270e661f0144270866270066"
)

DCB_OFF = 0x53C8        # u16 at ROM+0x36; header 35 B, entries 8 B
GPIO_OFF = 0x4BC6       # from DCB header +10; table v4.1, 6 B header, 6 B entries
CONN_OFF = 0x55E1       # from DCB header +20; header 5 B, entries 4 B

# Donor triples per IFP, parsed from the MSI PG150 donor BIOS.
# d = native DP (donor DCB[0], conn idx 0, GPIO17 HPD_D) -- default.
# e = native DP (donor DCB[4], conn idx 2 -> rewritten to 0, GPIO18 HPD_E)
# c = HDMI/TMDS (donor DCB[3], conn idx 1 -> rewritten to 0, GPIO27 HPD_C)
# a = HDMI/TMDS (donor DCB[9], conn idx 4 -> rewritten to 0, GPIO14 HPD_A;
#     connector word from the TU106 V19 HDMI-A entry, donor conn[4] is
#     the USB-C Alt-Mode entry for MS-V371). 
IFP_CHOICES = {
    "d": dict(dcb=(0x02800F66, 0x04600020), conn=0x00020046, gpio=17,
              gpio_stock="11ff0044ef00", gpio_new="11520044bf01"),
    "e": dict(dcb=(0x04822F76, 0x04600010), conn=0x01000246, gpio=18,
              gpio_stock="12ff0045ef00", gpio_new="125e0045bf01"),
    "c": dict(dcb=(0x02011F52, 0x00020010), conn=0x00010161, gpio=27,
              gpio_stock="1bff0043ef00", gpio_new="1b510043bf01"),
    "a": dict(dcb=(0x01044F32, 0x00020010), conn=0x00001361, gpio=14,
              gpio_stock="0eff0041ef00", gpio_new="0e070041bf01"),
}


def expect(raw: bytearray, off: int, want: bytes, label: str) -> None:
    got = bytes(raw[off:off + len(want)])
    if got != want:
        raise ValueError(f"[{label}] mismatch at 0x{off:x}: got {got.hex()}, want {want.hex()}")


TRANSPLANT_OFF = 0xEE50          # 1085-byte zero run in stock legacy image
DISPPLL_BODY_OFF = 0x75E0        # donor DEVINIT DispPLL sub (244 B incl. DONE)
DISPPLL_BODY_LEN = 244
UPHY_BODY_OFF = 0x76D4           # donor DEVINIT UPHY sub (349 B incl. DONE)
UPHY_BODY_LEN = 349
CALL_S1_OFF = 0x8857             # CMP DEVINIT: CALL stub after PMC RESET_END
CALL_S2_OFF = 0xDA0F             # CMP DEVINIT: CALL stub after PMGR seq call


def patch(stock: bytes, ifp: str, patch_gpio: bool = True,
          donor: bytes | None = None, minimal: bool = False,
          skip_bits: bool = False, skip_hdrlevels: bool = False,
          skip_immediates: bool = False, skip_pmc: bool = False,
          skip_bitd: bool = False, skip_bitu: bool = False) -> bytearray:
    # Effective step enables (--minimal turns everything but DCB/CONN off).
    do_bits = not minimal and not skip_bits
    do_bitd = do_bits and not skip_bitd
    do_bitu = do_bits and not skip_bitu
    do_hdr = not minimal and not skip_hdrlevels
    do_imm = not minimal and not skip_immediates
    do_pmc = not minimal and not skip_pmc
    if len(stock) != DUMP_LEN:
        raise ValueError(f"expected {DUMP_LEN}-byte PROM dump, got {len(stock)}")
    digest = hashlib.sha256(stock).hexdigest()
    if digest != STOCK_SHA256:
        raise ValueError(f"unsupported stock dump SHA256={digest} (want {STOCK_SHA256})")
    raw = bytearray(stock)
    ch = IFP_CHOICES[ifp]

    if raw[0:2] != b"\x55\xaa":
        raise ValueError("missing 55AA legacy image signature")
    pcir = struct.unpack_from("<H", raw, 0x18)[0]
    vid, did = struct.unpack_from("<HH", raw, pcir + 4)
    if (vid, did) != (0x10DE, 0x1E09):
        raise ValueError(f"refusing PCI {vid:04x}:{did:04x} (want 10DE:1E09 CMP 50HX)")

    # Layout assertions against the pinned stock dump.
    expect(raw, BIT_D_PTR, b"\x00\x00", "BIT d ptr (stock NULL)")
    expect(raw, BIT_U_REC, bytes.fromhex("0000020000"), "BIT U record")
    expect(raw, DP_SCRIPT, bytes.fromhex("420d02"), "DP script sig")
    if raw[DP_HDR_BYTE] != 0x19:
        raise ValueError(f"DP hdr byte at 0x{DP_HDR_BYTE:x} = {raw[DP_HDR_BYTE]:#x}, want 0x19")
    expect(raw, TMDS_SCRIPT, bytes.fromhex("220502"), "TMDS script sig")
    expect(raw, DP_LEVELS_OFF, STOCK_DP_LEVELS, "stock DP levels")
    if struct.unpack_from("<H", raw, 0x36)[0] != DCB_OFF:
        raise ValueError("DCB offset pointer mismatch")
    expect(raw, DCB_OFF, bytes.fromhex("41230008"), "DCB hdr ver/size/count/rlen")
    expect(raw, DCB_OFF + 6, struct.pack("<I", 0x4EDCBDCB), "DCB sig")
    if struct.unpack_from("<H", raw, DCB_OFF + 10)[0] != GPIO_OFF: raise ValueError("GPIO ptr mismatch")
    if struct.unpack_from("<H", raw, DCB_OFF + 20)[0] != CONN_OFF: raise ValueError("CONN ptr mismatch")
    for i in range(16):
        expect(raw, DCB_OFF + 35 + i * 8, struct.pack("<II", 0xE, 0), f"stock DCB[{i}] placeholder")
    expect(raw, CONN_OFF, bytes.fromhex("40050004"), "CONN hdr")
    for i in range(4):
        expect(raw, CONN_OFF + 5 + i * 4, b"\xff\x00\x00\x00", f"stock CONN[{i}] placeholder")
    gpio_entry_off = GPIO_OFF + 6 + ch["gpio"] * 6
    expect(raw, GPIO_OFF, bytes.fromhex("41062006"), "GPIO hdr")
    expect(raw, gpio_entry_off, bytes.fromhex(ch["gpio_stock"]), "GPIO HPD entry")

    # 1-2. BIT script root pointers.
    if do_bitd:
        struct.pack_into("<H", raw, BIT_D_PTR, DP_SCRIPT)
    if do_bitu:
        struct.pack_into("<H", raw, BIT_U_REC, TMDS_SCRIPT)
        raw[BIT_U_REC + 2:BIT_U_REC + 5] = b"\x00\x00\x00"
    # 3-4. DP script header + levels.
    if do_hdr:
        raw[DP_HDR_BYTE] = 0x28
        raw[DP_LEVELS_OFF:DP_LEVELS_OFF + DP_LEVELS_LEN] = DONOR_DP_LEVELS
    # 4b. DP before_link_training immediates (donor sub 0x5c77 vs CMP
    #     (skipped in --minimal bisect mode)
    #     sub 0x5d33 diff; same pattern as TU106 V19 section 5a):
    #     SOR subA mask/value, SOR_PLL0/2/4 word, SOR_PLL4 word.
    if do_imm:
        expect(raw, 0x5D58, bytes.fromhex("6e38c16140fcffffff01000000"), "DP before_lt subA op")
        raw[0x5D58:0x5D58 + 13] = bytes.fromhex("6e38c161400cf0ffff42040000")
        expect(raw, 0x5D65, bytes.fromhex("7a0cc0614010030001"), "DP before_lt PLL0 op")
        raw[0x5D65:0x5D65 + 9] = bytes.fromhex("7a0cc0614010030505")
        expect(raw, 0x5D77, bytes.fromhex("7ab8c1614000050000"), "DP before_lt PLL4 op")
        raw[0x5D77:0x5D77 + 9] = bytes.fromhex("7ab8c1614000050038")
    # 4c. DP before_link_speed field (donor scripts set 0x2000 in
    #     R[0x61c130] bits[15:12]; CMP stock scripts set 0x5000).
    #     CMP 8.1G script at 0x6024, 5.4G script at 0x6035 (the 2.7G/
    #     1.62G table entries alias the 5.4G script in the stock BIOS).
    if do_imm:
        for off in (0x6027, 0x6038):
            expect(raw, off, bytes.fromhex("6e30c16160ff0fffff00500000"), "DP link-speed op")
            raw[off + 10] = 0x20
    # 5. DCB count + entry[0] (+ conn-index nibble rewritten to 0).
    raw[DCB_OFF + 2] = 1
    w0, w1 = ch["dcb"]
    w0 = (w0 & ~0x0000F000) | 0x00000000  # byte1 high nibble (conn idx) -> 0
    struct.pack_into("<II", raw, DCB_OFF + 35, w0, w1)
    for i in range(1, 16):
        struct.pack_into("<II", raw, DCB_OFF + 35 + i * 8, 0x0000000F, 0)
    # 6. Connector count + entry[0].
    raw[CONN_OFF + 2] = 1
    struct.pack_into("<I", raw, CONN_OFF + 5, ch["conn"])
    # 7. HPD GPIO entry (skippable: with no board HPD circuit wired yet,
    #    the donor HPD config leaves the input floating/asserted and the
    #    driver can fail POST_START on phantom-connection timeouts).
    if patch_gpio and not minimal:
        raw[gpio_entry_off:gpio_entry_off + 6] = bytes.fromhex(ch["gpio_new"])
    # 8a. DEVINIT display-sub transplant (donor DispPLL + UPHY subs into
    #     the stock zero run; CMP calls a 1-byte DONE stub at both sites
    #     where the donor calls the real subs). Condition indices inside
    #     the transplanted DispPLL body are compatible: CMP condition
    #     0x09 is the same R[0xe8d0] bit4 poll (verified in both dumps).
    if donor is not None and not minimal:
        dimg = donor.find(b"\x55\xaa")
        if dimg < 0:
            raise ValueError("donor: no legacy image found")
        disppll = donor[dimg + DISPPLL_BODY_OFF: dimg + DISPPLL_BODY_OFF + DISPPLL_BODY_LEN]
        uphy = donor[dimg + UPHY_BODY_OFF: dimg + UPHY_BODY_OFF + UPHY_BODY_LEN]
        if disppll[:5] != bytes.fromhex("7a70721300") or disppll[-1] != 0x71:
            raise ValueError("donor DispPLL body signature mismatch")
        if uphy[:5] != bytes.fromhex("6e1c176100") or uphy[-1] != 0x71:
            raise ValueError("donor UPHY body signature mismatch")
        total = DISPPLL_BODY_LEN + UPHY_BODY_LEN
        if any(raw[TRANSPLANT_OFF:TRANSPLANT_OFF + total]):
            raise ValueError("transplant target region is not zeroed stock space")
        uphy_off = TRANSPLANT_OFF + DISPPLL_BODY_LEN
        expect(raw, CALL_S1_OFF, bytes.fromhex("5b7b76"), "S1 stub call")
        expect(raw, CALL_S2_OFF, bytes.fromhex("5b7b76"), "S2 stub call")
        raw[TRANSPLANT_OFF:TRANSPLANT_OFF + DISPPLL_BODY_LEN] = disppll
        raw[uphy_off:uphy_off + UPHY_BODY_LEN] = uphy
        struct.pack_into("<BH", raw, CALL_S1_OFF, 0x5B, TRANSPLANT_OFF)
        struct.pack_into("<BH", raw, CALL_S2_OFF, 0x5B, uphy_off)
    # 8b. DEVINIT PMC_ENABLE write: stock CMP clears PDISP enable
    #     (NV_REG R[0x200] &= 0xbfffeefe |= 0x00001101 at 0x8847; the
    #     retail donor writes |= 0x40001101). Without bit 30 the driver
    #     init leaves PDISP in reset regardless of the EFI pre-OS pulse.
    if do_pmc:
        expect(raw, 0x8847, bytes.fromhex("6e00020000feeeffbf01110000"), "DEVINIT PMC op")
        raw[0x8852] = 0x40
    # 8. Legacy image checksum (last image byte makes sum8 == 0).
    s = sum(raw[:LEGACY_SIZE]) & 0xFF
    raw[LEGACY_SIZE - 1] = (raw[LEGACY_SIZE - 1] - s) & 0xFF
    if sum(raw[:LEGACY_SIZE]) & 0xFF:
        raise RuntimeError("legacy checksum fix failed")
    return raw


def chain_end(data: bytes, start: int = 0) -> int:
    """End of the ROM image chain at `start` (PCIR/NPDS images, NPDE
    extended lengths and last-image flags) — port of the Panchovix
    loader's chain_end (nvidia-windows-vbios-vix-loader src/image.rs)."""
    def u16(o): return struct.unpack_from("<H", data, o)[0]
    at = start
    for _ in range(32):
        sig = u16(at)
        if sig not in (0xAA55, 0x4E56):
            raise ValueError(f"unexpected ROM signature {sig:#x} at {at:#x}")
        hdr = at + u16(at + 0x18)
        exp = b"PCIR" if sig == 0xAA55 else b"NPDS"
        if data[hdr:hdr + 4] != exp:
            raise ValueError(f"missing PCI data structure at {at:#x}")
        blocks = u16(hdr + 0x10)
        last = bool(data[hdr + 0x15] & 0x80)
        npde = (hdr + u16(hdr + 0x0A) + 0xF) & ~0xF
        if data[npde:npde + 4] == b"NPDE" and u16(npde + 4) in (0x100, 0x101):
            blocks = u16(npde + 8)
            if u16(npde + 6) >= 0x0B:
                last = bool(data[npde + 0x0A] & 0x80)
        if not blocks or at + blocks * 512 > len(data):
            raise ValueError(f"invalid image length at {at:#x}")
        at += blocks * 512
        if last:
            return at
    raise ValueError("image chain has no last image")


def verify(path: Path) -> int:
    d = path.read_bytes()
    if len(d) != DUMP_LEN or d[:2] != b"\x55\xaa":
        print(f"{path}: not a 1 MiB CMP50 PROM dump"); return 1
    print(f"{path}: sha256={hashlib.sha256(d).hexdigest()}")
    print(f" legacy sum8={sum(d[:LEGACY_SIZE]) & 0xff:#x} (want 0)")
    print(f" BIT d ptr=0x{struct.unpack_from('<H', d, BIT_D_PTR)[0]:x} (want {DP_SCRIPT:#x})")
    print(f" BIT U ptr=0x{struct.unpack_from('<H', d, BIT_U_REC)[0]:x} (want {TMDS_SCRIPT:#x})")
    print(f" DP hdr byte=0x{d[DP_HDR_BYTE]:02x} (want 0x28) levels_ok={bytes(d[DP_LEVELS_OFF:DP_LEVELS_OFF+DP_LEVELS_LEN]) == DONOR_DP_LEVELS}")
    cnt = d[DCB_OFF + 2]
    print(f" DCB count={cnt}")
    for i in range(max(cnt, 1)):
        w0, w1 = struct.unpack_from("<II", d, DCB_OFF + 35 + i * 8)
        print(f"  DCB[{i}] w0={w0:08x} w1={w1:08x}")
    print(f" CONN count={d[CONN_OFF+2]} entry0=0x{struct.unpack_from('<I', d, CONN_OFF+5)[0]:08x}")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="CMP 50HX (TU102) display software-VBIOS generator (v1). Never flash the output.")
    ap.add_argument("-i", "--input", type=Path, help="stock CMP 50HX PROM dump (1 MiB, EFI \\50hx_vbios.bin)")
    ap.add_argument("-o", "--output", type=Path, help="patched override dump to write (must not exist)")
    ap.add_argument("--ifp", choices=sorted(IFP_CHOICES), default="d",
                    help="donor IFP to transplant (default d = native DP, GPIO17 HPD)")
    ap.add_argument("--verify", type=Path, help="verify a generated dump and exit")
    ap.add_argument("--skip-gpio", action="store_true",
                    help="leave the HPD GPIO entry stock (headless acceptance tests)")
    ap.add_argument("--chain-out", type=Path,
                    help="also write the registry vbios chain (legacy..last image) to this path")
    ap.add_argument("--donor", type=Path,
                    help="donor PG150 (RTX 2080 Ti) BIOS file for DEVINIT DispPLL/UPHY transplant")
    ap.add_argument("--minimal", action="store_true",
                    help="bisect mode: DCB+connector patches only (no scripts/GPIO/PMC/transplant)")
    ap.add_argument("--skip-bits", action="store_true", help="bisect: skip BIT d/U pointer patches")
    ap.add_argument("--skip-hdrlevels", action="store_true", help="bisect: skip DP header/levels patches")
    ap.add_argument("--skip-immediates", action="store_true", help="bisect: skip DP script immediate patches")
    ap.add_argument("--skip-pmc", action="store_true", help="bisect: skip DEVINIT PMC byte patch")
    ap.add_argument("--skip-bitd", action="store_true", help="bisect: skip BIT d pointer patch")
    ap.add_argument("--skip-bitu", action="store_true", help="bisect: skip BIT U pointer patch")
    args = ap.parse_args()
    if args.verify:
        return verify(args.verify)
    if not args.input or not args.output:
        ap.error("-i/--input and -o/--output are required (or --verify)")
    try:
        stock = args.input.read_bytes()
        donor = args.donor.read_bytes() if args.donor else None
        out = patch(stock, args.ifp, patch_gpio=not args.skip_gpio, donor=donor,
                    minimal=args.minimal, skip_bits=args.skip_bits,
                    skip_hdrlevels=args.skip_hdrlevels,
                    skip_immediates=args.skip_immediates, skip_pmc=args.skip_pmc,
                    skip_bitd=args.skip_bitd, skip_bitu=args.skip_bitu)
        with args.output.open("xb") as f:
            f.write(out)
        if args.chain_out:
            end = chain_end(out, 0)
            args.chain_out.write_bytes(out[:end])
            print(f"chain: {end} bytes -> {args.chain_out} SHA256={hashlib.sha256(out[:end]).hexdigest()}")
    except (OSError, ValueError, RuntimeError) as e:
        ap.error(str(e))
    print(f"IFP-{args.ifp.upper()} override: {len(out)} bytes, SHA256={hashlib.sha256(out).hexdigest()}")
    print("Never flash this image to SPI. Load via the Windows driver `vbios` registry override only.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
