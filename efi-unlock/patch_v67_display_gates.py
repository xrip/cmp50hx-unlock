#!/usr/bin/env python3
"""Generate the display-probe V67 payload from blobs/v67_payload.bin.

Same insertion pattern as patch_v67_gen3_gates.py, extended from the two
Gen3 writer blocks to six: the first two are the proven Gen3 gates, the
last four open the display floorsweep + PMGR gates used by the CMP 40HX
display unlock (Cyridd/cmpunlocker v3.2.x, cat3399/cmp40hx-display-unlock)
and by physicsdolphin/nv-uefi-unlocker's Turing gate list:

  block 1: write 0xFFFFFFFF -> DEBUGCTRL_PLM   (BAR0 0x210E0)   [Gen3, proven on TU102]
  block 2: write 0xFFFFFFFF -> XP3G_PLM0       (BAR0 0x8E1B0)   [Gen3, proven on TU102]
  block 3: write 0xFFFFFFFF -> FLOORSWEEP_PLM  (BAR0 0x210DC)   [display]
  block 4: write 0xFFFFFFFF -> PMGR_E5C4_PLM   (BAR0 0x0E5C4)   [display]
  block 5: write 0xFFFFFFFF -> PMGR_E2B0_PLM   (BAR0 0x0E2B0)   [display]
  block 6: write 0xFFFFFFFF -> PMGR_E2B4_PLM   (BAR0 0x0E2B4)   [display]

Blocks are inserted right after the FECS-postlock writer at signature
offset 0xBB84 and before the WPR2-HI block, exactly like the Gen3 script:
each block's value arrives via the previous block's "next" slot (0xBB7C
feeds block 1), the last block's next slot carries 0 (the stock WPR2-HI
value). All following slots shift by 0x120 (6 blocks * 0x30); the last
0x120 bytes of the canary gap before the F900 first-stack frame drop.
Fails loudly if the expected stock slots are not found, so a payload
layout change cannot silently produce a wrong image.

Usage: patch_v67_display_gates.py <src.bin> <dst.bin>
"""
import struct
import sys

SIG_SIZE = 0xFA00
INSERT_OFF = 0xBB88

# (BAR0 address, value) in ROP-chain order. Values: every gate opens with
# 0xFFFFFFFF, mirroring patch_v67_gen3_gates.py.
BLOCKS = [
    (0x000210E0, 0xFFFFFFFF),  # DEBUGCTRL_PLM (Gen3, hardware-proven on TU102)
    (0x0008E1B0, 0xFFFFFFFF),  # XP3G_PLM0 (Gen3, hardware-proven on TU102)
    (0x000210DC, 0xFFFFFFFF),  # FLOORSWEEP_PLM (display; TU106-proven, TU102 to verify)
    (0x0000E5C4, 0xFFFFFFFF),  # PMGR_E5C4_PLM
    (0x0000E2B0, 0xFFFFFFFF),  # PMGR_E2B0_PLM
    (0x0000E2B4, 0xFFFFFFFF),  # PMGR_E2B4_PLM
]
BLOCK_SIZE = 0x30
SHIFT = len(BLOCKS) * BLOCK_SIZE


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

    # Stock-layout assertions (fail closed on any drift), same as Gen3 script.
    assert dw(data, 0xBB7C) == 0x00000000, "0xBB7C next-value != 0"
    assert dw(data, 0xBB84) == 0x000010AA, "0xBB84 FECS-postlock writer not found"
    assert dw(data, 0xBB88) == 0x00000CBD, "0xBB88 WPR2-HI guard not found"
    assert dw(data, 0xBB98) == 0x001FA828, "0xBB98 WPR2-HI addr not found"
    assert dw(data, 0xBB68) == 0x00409650, "0xBB68 FECS-PLM addr not found"
    # The payload layout wraps: the F900 first-stack frame lives at the
    # very end of the file, so only the middle segment [INSERT_OFF, 0xF900)
    # shifts; the last SHIFT bytes of the canary gap before the F900 frame
    # (uniform 0xCBD fill) drop to make room.
    first_stack_off = 0xF900
    mid_tail = data[first_stack_off - SHIFT:first_stack_off]
    assert all(dw(mid_tail, i) == 0x00000CBD for i in range(0, SHIFT, 4)), \
        "canary gap before the F900 frame not uniform; refusing to shift"

    words = []
    for i, (addr, _val) in enumerate(BLOCKS):
        next_value = BLOCKS[i + 1][1] if i + 1 < len(BLOCKS) else 0x00000000
        words += writer_block(addr, next_value)
    assert len(words) * 4 == SHIFT

    out = bytearray(data[:INSERT_OFF])
    out += b"".join(struct.pack("<I", v) for v in words)
    out += data[INSERT_OFF:first_stack_off - SHIFT]
    out += data[first_stack_off:]
    assert len(out) == SIG_SIZE
    assert out[first_stack_off:] == data[first_stack_off:], "F900 frame moved"

    # Block 1's value arrives via the previous block's next slot at 0xBB7C.
    put(out, 0xBB7C, BLOCKS[0][1])

    # Verify every inserted block and the shifted WPR2-HI block.
    for i, (addr, val) in enumerate(BLOCKS):
        base = INSERT_OFF + i * BLOCK_SIZE
        assert dw(out, base + 0x10) == addr, f"block {i} addr slot wrong"
        assert dw(out, base + 0x2C) == 0x000010AA, f"block {i} writer wrong"
        expected_next = BLOCKS[i + 1][1] if i + 1 < len(BLOCKS) else 0x00000000
        assert dw(out, base + 0x24) == expected_next, f"block {i} next-value wrong"
    shifted = INSERT_OFF + SHIFT
    assert dw(out, shifted) == 0x00000CBD, "shifted WPR2-HI guard wrong"
    assert dw(out, shifted + 0x10) == 0x001FA828, "shifted WPR2-HI addr wrong"

    open(dst, "wb").write(out)
    names = ", ".join(f"{a:#x}" for a, _ in BLOCKS)
    print(f"wrote {dst}: display-gates payload ({len(BLOCKS)} blocks: {names} at {INSERT_OFF:#x})")


if __name__ == "__main__":
    main()
