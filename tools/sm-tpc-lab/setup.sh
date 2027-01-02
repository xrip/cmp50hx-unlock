#!/usr/bin/env bash
set -euo pipefail
here=$(dirname "$(realpath "$0")")
work=$(mktemp -d "$1/sm-$2.XXXXXX")
cd "$work"
export CARGO_TARGET_DIR="$work/nvuu/target"
fetch() {
    git init -q "$1"
    git -C "$1" fetch -q --depth=1 "https://github.com/$2.git" "$3"
    git -C "$1" checkout -q --detach "$3"
}
fetch bench ProjectPhysX/OpenCL-Benchmark bf14fde1d84401a6a3114171be888f5ab4993149
g++ bench/src/*.cpp -std=c++17 -pthread -O -Wno-comment -Ibench/src/OpenCL/include -Lbench/src/OpenCL/lib -lOpenCL -o OpenCL-Benchmark
install -m755 OpenCL-Benchmark /usr/local/bin/cmp-opencl

esp=/boot/efi
if ! mountpoint -q "$esp" || [[ ! -f $esp/EFI/ubuntu/shimx64.efi ]]; then
    echo "SM: no mounted Ubuntu EFI system partition. Tools only."
    exit 0
fi
if [[ -f $esp/tx.ini ]]; then
    cp "$esp/tx.ini" "$work/tx.ini.before"
    echo "SM: retained existing NVUU profile. Backup: $work/tx.ini.before"
    exit 0
fi
if ! mokutil --sb-state | grep -qi "SecureBoot disabled"; then
    echo "SM: sign the NVUU loader before activation. Tools only."
    exit 0
fi
mapfile -t cards < <(lspci -Dn -d 10de:1e09 | cut -d' ' -f1)
(( ${#cards[@]} > 0 )) || exit 1
part=$(findmnt -n -o SOURCE "$esp")
disk=$(lsblk -ndo PKNAME "$part")
num=$(cat "/sys/class/block/${part##*/}/partition")
[[ -b /dev/$disk && $num =~ ^[0-9]+$ ]]
efibootmgr > "$work/boot.before"
fetch nvuu physicsdolphin/nv-uefi-unlocker bcb392ef768c101e520447cb77a35af025fb11ce
cd nvuu
git apply "$here/nvuu-multi-bdf-tpc.patch"
if ! command -v rustup >/dev/null; then
    apt-get install -y rustup
fi
rustup toolchain install stable --profile minimal --target x86_64-unknown-uefi
cargo +stable build --release -p assets
cargo +stable efi-tx
bash release/make-usbroot.sh --family tu10x --tu10x-payload all-gates \
    --assets target/release/assets --boot-efi target/x86_64-unknown-uefi/release/loader.efi \
    --auto-run 5 --chain-target ubuntu --no-install-prompt --out "$work/stage"
cd "$work/stage"
test -s EFI/BOOT/BOOTX64.EFI
grep -q '^chain_target' tx.ini
printf '\nquadro = false\nselect_bdf = %s\ntpc_unlock = all-off\n' "$(IFS=,; echo "${cards[*]}")" >> tx.ini
# TU102 can report no usable VRAM size until Linux loads the driver.
pairs=()
for card in "${cards[@]}"; do
    case ",${3:-}," in
        *",$card,"*) pairs+=("$card=15/9") ;;
    esac
done
if (( ${#pairs[@]} )); then
    printf 'rebar = 0/0,%s\n' "$(IFS=,; echo "${pairs[*]}")" >> tx.ini
    printf 'rebar_route = auto\nrebar_realloc = auto\nacpi_widen = 0/0\n' >> tx.ini
fi
shopt -s nullglob
files=(*.bin nvuu-stick.json tx.ini)
for file in "${files[@]}" EFI/CMP50-SM/BOOTX64.EFI; do
    [[ ! -e $esp/$file ]] || { echo "SM: existing file $file. Kept current boot path."; exit 1; }
done
mkdir -p "$esp/EFI/CMP50-SM"
cp EFI/BOOT/BOOTX64.EFI "$esp/EFI/CMP50-SM/"
cp "${files[@]}" "$esp/"
sync
efibootmgr -c -d "/dev/$disk" -p "$num" -L 'CMP50 SM' -l '\EFI\CMP50-SM\BOOTX64.EFI'
echo "SM: staged all-off for active GPCs. Original boot order: $work/boot.before"
