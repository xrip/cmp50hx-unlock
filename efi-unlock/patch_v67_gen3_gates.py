#!/usr/bin/env python3
"""Generate the Gen3-gates V67 payload from blobs/v67_payload.bin.

Inserts two writer blocks into the payload ROP chain (the same insertion
pattern the Linux kernel patch 01 uses for its XP3G blocks), right after
the FECS-postlock writer at signature offset 0xBB84 and before the WPR2-HI
block:

  block 1: write 0xFFFFFFFF -> DEBUGCTRL_PLM (BAR0 0x210E0)
  block 2: write 0xFFFFFFFF -> XP3G_PLM0     (BAR0 0x8E1B0)

The value for each block arrives via the previous block's "next" slot:
0xBB7C (feeding WPR2-HI with 0 in the stock payload) becomes 0xFFFFFFFF
for block 1, block 1's next slot is 0xFFFFFFFF for block 2, and block 2's
next slot is 0 (preserving the stock WPR2-HI value). All following slots
shift by 0x60; the last 0x60 bytes of the 0xFA00 signature (uniform canary
fill) are dropped. Fails loudly if the expected stock slots are not found,
so a payload-layout change cannot silently produce a wrong image.

Usage: patch_v67_gen3_gates.py <src.bin> <dst.bin>
"""
import struct
import sys

SIG_SIZE = 0xFA00
INSERT_OFF = 0xBB88
SHIFT = 0x60


def dw(buf, off):
    return struct.unpack_from("<I", buf, off)[0]


def put(buf, off, val):
    struct.pack_into("<I", buf, off, val)


def writer_block(addr, next_value):
    return [
        0x00000CBD,  # guard (value -> r10 slot)
        0x00000000,  # pop r3
        0x00000000,  # pop r2
        0x00000000,  # pop r1
        addr,        # target register
        0x00000CBD,  # guard
        0x00001F89,  # form-args gadget
        0x00000000,  # pop r2
        0x00000000,  # pop r1
        next_value,  # next block's value
        0x00000CBD,  # guard
        0x000010AA,  # BAR0 writer gadget
    ]


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    src, dst = sys.argv[1], sys.argv[2]
    data = bytearray(open(src, "rb").read())
    assert len(data) == SIG_SIZE, f"payload size {len(data):#x} != {SIG_SIZE:#x}"

    # Stock-layout assertions (fail closed on any drift).
    assert dw(data, 0xBB7C) == 0x00000000, "0xBB7C next-value != 0"
    assert dw(data, 0xBB84) == 0x000010AA, "0xBB84 FECS-postlock writer not found"
    assert dw(data, 0xBB88) == 0x00000CBD, "0xBB88 WPR2-HI guard not found"
    assert dw(data, 0xBB98) == 0x001FA828, "0xBB98 WPR2-HI addr not found"
    assert dw(data, 0xBB68) == 0x00409650, "0xBB68 FECS-PLM addr not found"
    # The payload layout wraps: the F900 first-stack frame lives at the
    # very end of the file, so only the middle segment [INSERT_OFF, 0xF900)
    # shifts; its last 0x60 bytes (canary fill before the F900 frame) drop.
    first_stack_off = 0xF900
    mid_tail = data[first_stack_off - SHIFT:first_stack_off]
    assert all(dw(mid_tail, i) == 0x00000CBD for i in range(0, SHIFT, 4)), \
        "canary gap before the F900 frame not uniform; refusing to shift"

    blocks = writer_block(0x000210E0, 0xFFFFFFFF)   # DEBUGCTRL_PLM
    blocks += writer_block(0x0008E1B0, 0x00000000)  # XP3G_PLM0
    assert len(blocks) * 4 == SHIFT

    out = bytearray(data[:INSERT_OFF])
    out += b"".join(struct.pack("<I", v) for v in blocks)
    out += data[INSERT_OFF:first_stack_off - SHIFT]
    out += data[first_stack_off:]
    assert len(out) == SIG_SIZE
    assert out[first_stack_off:] == data[first_stack_off:], "F900 frame moved"

    # Block 1's value arrives via the previous block's next slot at 0xBB7C.
    put(out, 0xBB7C, 0xFFFFFFFF)

    # Verify the inserted region and the shifted WPR2-HI block.
    assert dw(out, 0xBB98) == 0x000210E0, "DEBUGCTRL_PLM addr slot wrong"
    assert dw(out, 0xBBAC) == 0xFFFFFFFF, "block1 next-value wrong"
    assert dw(out, 0xBBB4) == 0x000010AA, "block1 writer wrong"
    assert dw(out, 0xBBC8) == 0x0008E1B0, "XP3G_PLM0 addr slot wrong"
    assert dw(out, 0xBBDC) == 0x00000000, "block2 next-value wrong"
    assert dw(out, 0xBBE8) == 0x00000CBD, "shifted WPR2-HI guard wrong"
    assert dw(out, 0xBBF8) == 0x001FA828, "shifted WPR2-HI addr wrong"

    open(dst, "wb").write(out)
    print(f"wrote {dst}: Gen3 gates payload (DEBUGCTRL_PLM + XP3G_PLM0 blocks at {INSERT_OFF:#x})")


if __name__ == "__main__":
    main()
