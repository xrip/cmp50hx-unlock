#!/usr/bin/env python3
"""Build a Linux suite installer from the tracked release tree."""
import hashlib
import io
from pathlib import Path
import subprocess
import tarfile

files = "install.sh build.sh install-initramfs.sh patches verify cmp50hx linux-gen3 idle-governor tuning tools/gds-nvme tools/sm-tpc-lab docs/GDS-NVME.md docs/SM-TPC-SCREENING.md docs/LINUX-GEN3.md docs/P2P.md docs/RELEASE-2.2.0.md LICENSE".split()
archive = subprocess.check_output(["git", "-c", "core.autocrlf=false", "archive", "--format=tar", "HEAD", *files])
payload = io.BytesIO()
with tarfile.open(fileobj=io.BytesIO(archive)) as src, tarfile.open(fileobj=payload, mode="w:gz") as dst:
    for item in src:
        dst.addfile(item, src.extractfile(item) if item.isfile() else None)
    version = b"v2.2.0\n"
    marker = tarfile.TarInfo("SUITE_VERSION")
    marker.size = len(version)
    dst.addfile(marker, io.BytesIO(version))

data = payload.getvalue()
header = b"""#!/bin/bash
set -euo pipefail
if (( EUID != 0 )); then exec sudo bash "$0" "$@"; fi
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
tail -c SIZE "$0" > "$stage/payload.tgz"
echo "HASH  $stage/payload.tgz" | sha256sum -c -
mkdir "$stage/suite"
tar -xzf "$stage/payload.tgz" -C "$stage/suite"
bash "$stage/suite/install.sh" "$@"
exit 0
"""
out = Path("cmp50hx-suite-linux.run")
out.write_bytes(header.replace(b"SIZE", str(len(data)).encode()).replace(
    b"HASH", hashlib.sha256(data).hexdigest().encode()) + data)
out.chmod(0o755)
Path(out.name + ".sha256").write_text(hashlib.sha256(out.read_bytes()).hexdigest() + "  " + out.name + "\n")
