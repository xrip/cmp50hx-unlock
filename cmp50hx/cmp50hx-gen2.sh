#!/usr/bin/env bash
# CMP 50HX PCIe Gen2/Gen3 unlock + auto-retrain (deterministic policy method).
#
# The card's PCIe target-speed registers are GSP-clobbered ~100 ms after the
# driver's boot-window policy runs, so waiting for a "self-unlock" is
# unreliable (observed on kernel 6.8.0-139: no flip for 12+ minutes, because
# the driver's retrain gate then always skips). Instead we apply the unlock
# policy ourselves through BAR0 — the same register set patch 01 writes — and
# kick LTSSM, which makes the card adopt the unlocked capability set at once
# (adoption is one-shot per power cycle, so this must run before anything
# else adopts the locked set; the boot order guarantees that). Then we mirror
# the card's target onto the upstream port and fire Retrain Link until the
# link reaches the card's target generation. Retrain Link is safe under load
# and harmless to repeat.
#
# Target generation: CMP50_PCIE_GEN=3 (default) or 2. Gen3 first clears the
# three volatile Gen3-disable fuse shadows (0x21250/0x2157c/0x21580) with
# the CMP 40HX Row-0 resense sequence — no OTP writes, FUSE_WDATA untouched —
# then applies the Gen3 policy (CFG bits=3, PL_RATE=3<<17, CYA bits 2+3
# clear). If the fuse stage is blocked or the card adopts only Gen2, or the
# 8 GT/s retrain does not train, the card silently falls back to Gen2.
# Set CMP50_PCIE_GEN=2 for the proven Gen2-only behaviour.
#
# Register map (BAR0): MISC1 0x8841c, LTSSM 0x8872c, CFG0 0x8c040,
# PL_RATE 0x8c1c0, CYA0 0x8c2c0, XP3G_VAL0 0x8e120, XP3G_OVR0 0x8e110,
# XP3G_PLM0 (gate) 0x8e1b0. XP3G_VAL3/OVR3 from the driver policy are
# omitted: an A/B on 2026-09-13 proved the unlock works without them.
set -u

TARGET_GEN="${CMP50_PCIE_GEN:-3}"
case "${TARGET_GEN}" in
    2|3) ;;
    *) echo "cmp50hx-gen2: CMP50_PCIE_GEN must be 2 or 3 (got '${TARGET_GEN}')" >&2; exit 2 ;;
esac

TIMEOUT_MIN=20      # give up after this many minutes
POLL_SEC=15         # how often to retry (gate opens ~5 s after boot)
RETRAIN_WAIT_SEC=3  # how long to wait for the link to come back up

log() { echo "cmp50hx-gen2: $*"; }

# Applies the target-generation policy + LTSSM kick via BAR0. Prints one of:
#   GATE_CLOSED          PLM gate not open yet (driver still booting)
#   ADOPTED tls=N cap=N  policy applied, card adopted the unlocked set
#   ALREADY tls=N cap=N  card already unlocked (CAP >= gen)
apply_policy() { # $1 = BDF, $2 = generation (2 or 3)
    python3 - "$1" "$2" <<'EOF'
import mmap, subprocess, sys
bdf, gen = sys.argv[1], int(sys.argv[2])
R = dict(MISC1=0x8841C, LTSSM=0x8872C, CFG0=0x8C040, PL_RATE=0x8C1C0,
         CYA0=0x8C2C0, OVR0=0x8E110, VAL0=0x8E120, PLM0=0x8E1B0)
f = open(f'/sys/bus/pci/devices/{bdf}/resource0', 'r+b')
m = mmap.mmap(f.fileno(), 0x90000)
rd = lambda o: int.from_bytes(m[o:o+4], 'little')
wr = lambda o, v: m.__setitem__(slice(o, o+4), v.to_bytes(4, 'little'))
if rd(R['PLM0']) != 0xFFFFFFFF:
    print("GATE_CLOSED"); sys.exit(0)
cap = int(subprocess.run(['setpci', '-s', bdf, 'CAP_EXP+0c.L'],
                         capture_output=True, text=True).stdout, 16)
tls = int(subprocess.run(['setpci', '-s', bdf, 'CAP_EXP+30.W'],
                         capture_output=True, text=True).stdout, 16) & 0xf
if (cap & 0xf) >= gen:
    print(f"ALREADY tls={tls} cap={cap & 0xf}"); sys.exit(0)
# Gen3 additionally clears PRIV_MISC_1 bit31 (TU102 Gen3 gate; with it set
# the adoption clamps to Gen2 even with the fuse trio cleared).
misc1_clear = ((1 << 12) | (1 << 14)) | ((1 << 31) if gen >= 3 else 0)
wr(R['MISC1'], (rd(R['MISC1']) | ((1 << 11) | (1 << 13))) & ~misc1_clear)
wr(R['VAL0'], 0); wr(R['OVR0'], 1)
cya_clear = (1 << 2) | ((1 << 3) if gen >= 3 else 0)
wr(R['CYA0'], rd(R['CYA0']) & ~cya_clear)
wr(R['CFG0'], (rd(R['CFG0']) & ~0x000C0000) | (gen << 18))
wr(R['PL_RATE'], (rd(R['PL_RATE']) & ~0x00060000) | (gen << 17))
wr(R['LTSSM'], 6)
cap = int(subprocess.run(['setpci', '-s', bdf, 'CAP_EXP+0c.L'],
                         capture_output=True, text=True).stdout, 16)
tls = int(subprocess.run(['setpci', '-s', bdf, 'CAP_EXP+30.W'],
                         capture_output=True, text=True).stdout, 16) & 0xf
print(f"ADOPTED tls={tls} cap={cap & 0xf}")
EOF
}

# Clears the three volatile Gen3-disable fuse shadows via the CMP 40HX
# Row-0 resense sequence. Prints one of:
#   FUSE_ALREADY   all three shadows already 0
#   FUSE_CLEARED   cleared and verified (SEC2/GSP back in production mode)
#   FUSE_BLOCKED   gates/preflight/sense failed; caller falls back to Gen2
#   FUSE_VERIFY_FAIL cleared writes did not verify; caller falls back to Gen2
fuse_clear() { # $1 = BDF
    python3 - "$1" <<'EOF'
import mmap, sys, time
bdf = sys.argv[1]
CTRL, WDATA, EN_OVR, DBGCTRL = 0x21000, 0x2100C, 0x21040, 0x21060
DBG_PLM = 0x210E0
GEN3 = (0x21250, 0x2157C, 0x21580)
SHADOW_START, SHADOW_END = 0x21100, 0x22000
bad = lambda v: v == 0xFFFFFFFF or (v & 0xFFFF0000) == 0xBADF0000
f = open(f'/sys/bus/pci/devices/{bdf}/resource0', 'r+b')
m = mmap.mmap(f.fileno(), 0x90000)
rd = lambda o: int.from_bytes(m[o:o+4], 'little')
wr = lambda o, v: m.__setitem__(slice(o, o+4), v.to_bytes(4, 'little'))
if all(rd(o) == 0 for o in GEN3):
    print("FUSE_ALREADY"); sys.exit(0)
ctrl, dbg = rd(CTRL), rd(DBGCTRL)
if (bad(ctrl) or bad(dbg) or (ctrl & 0x1F0000) != 0x40000 or (ctrl & 3) != 0
        or rd(WDATA) != 0 or not (rd(DBG_PLM) & 0x10)):
    print("FUSE_BLOCKED"); sys.exit(0)
pre = {o: rd(o) for o in range(SHADOW_START, SHADOW_END, 4)}
wr(DBGCTRL, dbg | 0x20)
wr(CTRL, 3)  # CMD_SENSE_CTRL: resense Row 0/1 as zero
ok = False
for i in range(5000):
    c = rd(CTRL)
    if bad(c):
        break
    if i > 5 and (c & 0x1F0000) == 0x40000:
        ok = rd(WDATA) == 0
        break
    time.sleep(0.01)
wr(CTRL, 0)
wr(DBGCTRL, dbg)
if not ok:
    print("FUSE_BLOCKED"); sys.exit(0)
wr(EN_OVR, 1)
for off, val in pre.items():
    if off in GEN3 or bad(val):
        continue
    if rd(off) != val:
        wr(off, val)
for off in GEN3:
    wr(off, 0)
time.sleep(0.001)
ok = (rd(EN_OVR) == 1 and all(rd(o) == 0 for o in GEN3)
      and rd(0x21434) == 1 and rd(0x2174C) == 1
      and not bad(rd(0x840408)) and not bad(rd(0x110408))
      and not (rd(0x840408) & (1 << 20)) and not (rd(0x110408) & (1 << 20))
      and rd(WDATA) == 0)
wr(DBG_PLM, 0xFFFFFF8F)  # close the gate again
print("FUSE_CLEARED" if ok else "FUSE_VERIFY_FAIL")
EOF
}

link_gen() { # $1 = BDF; prints current generation 0..5
    case "$(cat "/sys/bus/pci/devices/$1/current_link_speed" 2>/dev/null)" in
        *2.5*)  echo 1 ;;
        *5.0*)  echo 2 ;;
        *8.0*)  echo 3 ;;
        *16.0*) echo 4 ;;
        *32.0*) echo 5 ;;
        *)      echo 0 ;;
    esac
}

gpu_tls() { # $1 = BDF; prints the card's target generation
    local t
    t=$(setpci -s "$1" CAP_EXP+30.W 2>/dev/null)
    echo $(( 0x${t:-0} & 0xf ))
}

cap_gen() { # $1 = BDF; prints the card's advertised max generation (LNKCAP)
    local t
    t=$(setpci -s "$1" CAP_EXP+0c.L 2>/dev/null)
    echo $(( 0x${t:-0} & 0xf ))
}

retrain() { # $1 = upstream bridge BDF; $2 = target generation
    local ctl2 ctl
    ctl2=$(setpci -s "$1" CAP_EXP+30.W)
    setpci -s "$1" CAP_EXP+30.W="$(printf '%04x' $(( (0x$ctl2 & ~0xf) | $2 )))"
    ctl=$(setpci -s "$1" CAP_EXP+10.W)
    setpci -s "$1" CAP_EXP+10.W="$(printf '%04x' $(( 0x$ctl | 0x20 )))"
}

bfds=$(lspci -Dnn 2>/dev/null | awk '/10de:1e09/ {print $1}')
if [[ -z "${bfds}" ]]; then
    log "no CMP 50HX (10de:1e09) found; nothing to do"
    exit 0
fi

declare -A eff_gen=()
deadline=$(( $(date +%s) + TIMEOUT_MIN * 60 ))
while :; do
    all_fast=1
    for bdf in ${bfds}; do
        desired=${eff_gen[${bdf}]:-${TARGET_GEN}}
        upstream=$(basename "$(dirname "$(readlink -f "/sys/bus/pci/devices/${bdf}")")")
        gpu_cap=$(cap_gen "${bdf}")
        up_cap=$(cap_gen "${upstream}")
        if (( gpu_cap > 0 && desired > gpu_cap )); then
            log "${bdf}: GPU LnkCap max Gen${gpu_cap}; capping this card's target"
            desired=${gpu_cap}
            eff_gen[${bdf}]=${desired}
        fi
        if (( up_cap > 0 && desired > up_cap )); then
            log "${bdf}: upstream ${upstream} advertises max Gen${up_cap}; capping this card's target"
            desired=${up_cap}
            eff_gen[${bdf}]=${desired}
        fi
        tgt=${desired}
        cap=$(cap_gen "${bdf}")
        (( tgt > cap )) && tgt=${cap}
        cur=$(link_gen "${bdf}")
        if (( desired <= cap && cur >= desired )); then
            continue
        fi
        all_fast=0
        if (( cap < desired )); then
            polgen=${desired}
            if (( desired >= 3 )); then
                out=$(fuse_clear "${bdf}" 2>/dev/null)
                case "${out}" in
                    FUSE_CLEARED|FUSE_ALREADY)
                        log "${bdf}: ${out}"
                        ;;
                    *)
                        log "${bdf}: Gen3 fuse stage ${out:-failed}; falling back to Gen2 policy"
                        polgen=2
                        ;;
                esac
            fi
            out=$(apply_policy "${bdf}" "${polgen}" 2>/dev/null)
            case "${out}" in
                GATE_CLOSED)
                    log "${bdf}: PLM gate not open yet; retrying"
                    ;;
                ADOPTED*|ALREADY*)
                    log "${bdf}: ${out}"
                    ;;
                *)
                    log "${bdf}: policy apply failed (${out}); retrying"
                    ;;
            esac
            cap=$(cap_gen "${bdf}")
            if (( desired > cap )); then
                eff_gen[${bdf}]=2
                desired=2
            fi
            tgt=${desired}
            (( tgt > cap )) && tgt=${cap}
            (( tgt < 2 )) && continue
        fi
        log "${bdf}: card unlocked (target Gen${tgt}), firing retrain via ${upstream} (link now Gen${cur})"
        retrain "${upstream}" "${tgt}"
        for _ in $(seq 1 $(( RETRAIN_WAIT_SEC * 10 ))); do
            [[ "$(link_gen "${bdf}")" -ge ${tgt} ]] && break
            sleep 0.1
        done
        cur=$(link_gen "${bdf}")
        if (( cur >= tgt )); then
            log "${bdf}: PASS, link at $(cat "/sys/bus/pci/devices/${bdf}/current_link_speed")"
        else
            log "${bdf}: retrain fired, link still at Gen${cur} < Gen${tgt} (will retry)"
            if (( tgt >= 3 )); then
                log "${bdf}: Gen3 retrain failed; falling back to Gen2"
                eff_gen[${bdf}]=2
            fi
        fi
    done
    if [[ ${all_fast} -eq 1 ]]; then
        log "all CMP 50HX cards at their target generation"
        exit 0
    fi
    if [[ $(date +%s) -ge ${deadline} ]]; then
        log "TIMEOUT after ${TIMEOUT_MIN} min; some card(s) below target"
        exit 1
    fi
    sleep "${POLL_SEC}"
done
