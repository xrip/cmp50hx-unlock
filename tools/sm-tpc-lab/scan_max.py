#!/usr/bin/env python3
"""Cold-boot TPC masks, collect results, and activate the largest passing mask."""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

import sm_tpc_lab as lab
from sm_tpc_common import normalize_bdf


def default_program(name: str) -> str:
    found = shutil.which(name)
    if found:
        return found
    if os.name == "nt":
        candidates = [
            Path(rf"C:\Program Files\Git\usr\bin\{name}.exe"),
            Path(rf"C:\Windows\System32\OpenSSH\{name}.exe"),
        ]
        for candidate in candidates:
            if candidate.is_file():
                return str(candidate)
    return name


def make_magic_packet(mac: str) -> bytes:
    compact = re.sub(r"[:-]", "", mac)
    if not re.fullmatch(r"[0-9a-fA-F]{12}", compact):
        raise ValueError("WoL MAC must contain six hex byte pairs")
    return b"\xff" * 6 + bytes.fromhex(compact) * 16


class RemoteHost:
    def __init__(self, args: argparse.Namespace):
        self.args = args
        self.destination = f"{args.user}@{args.host}"

    def ssh(self, command: str, timeout: int = 15, allow_failure: bool = False) -> subprocess.CompletedProcess:
        arguments = [
            self.args.ssh,
            "-i",
            self.args.ssh_key,
            "-o",
            "IdentitiesOnly=yes",
            "-o",
            "BatchMode=yes",
            "-o",
            "ConnectTimeout=5",
            self.destination,
            command,
        ]
        try:
            result = subprocess.run(
                arguments,
                capture_output=True,
                text=True,
                timeout=timeout,
            )
        except subprocess.TimeoutExpired as error:
            if not allow_failure:
                raise
            stdout = error.stdout.decode() if isinstance(error.stdout, bytes) else error.stdout or ""
            stderr = error.stderr.decode() if isinstance(error.stderr, bytes) else error.stderr or ""
            return subprocess.CompletedProcess(arguments, 124, stdout, stderr)
        if result.returncode != 0 and not allow_failure:
            raise RuntimeError(result.stderr.strip() or f"SSH command failed with {result.returncode}")
        return result

    def upload(self, local: Path, remote: str) -> None:
        result = subprocess.run(
            [
                self.args.scp,
                "-i",
                self.args.ssh_key,
                "-o",
                "IdentitiesOnly=yes",
                "-o",
                "BatchMode=yes",
                str(local),
                f"{self.destination}:{remote}",
            ],
            capture_output=True,
            text=True,
            timeout=60,
        )
        if result.returncode != 0:
            raise RuntimeError(result.stderr.strip() or f"SCP upload failed with {result.returncode}")

    def download(self, remote: str, local: Path) -> None:
        local.parent.mkdir(parents=True, exist_ok=True)
        result = subprocess.run(
            [
                self.args.scp,
                "-i",
                self.args.ssh_key,
                "-o",
                "IdentitiesOnly=yes",
                "-o",
                "BatchMode=yes",
                f"{self.destination}:{remote}",
                str(local),
            ],
            capture_output=True,
            text=True,
            timeout=60,
        )
        if result.returncode != 0:
            raise RuntimeError(result.stderr.strip() or f"SCP download failed with {result.returncode}")

    def boot_id(self) -> str | None:
        result = self.ssh("cat /proc/sys/kernel/random/boot_id", timeout=15, allow_failure=True)
        if result.returncode != 0:
            return None
        return result.stdout.strip()

    def ensure_online(self, wake: bool) -> str:
        current = self.boot_id()
        if current:
            return current
        if not wake:
            raise RuntimeError("host is offline; warm reboot mode cannot start it")
        deadline = time.monotonic() + self.args.boot_timeout
        while time.monotonic() < deadline:
            self.send_wol()
            time.sleep(5)
            current = self.boot_id()
            if current:
                self.wait_driver_idle()
                return current
        raise TimeoutError("WoL did not start the host")

    def send_wol(self) -> None:
        packet = make_magic_packet(self.args.wol_mac)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
            udp.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
            udp.sendto(packet, (self.args.wol_broadcast, self.args.wol_port))

    def wait_driver_idle(self) -> None:
        deadline = time.monotonic() + self.args.boot_timeout
        while time.monotonic() < deadline:
            result = self.ssh("systemctl is-active cmp50hx-gen3.service || true", timeout=8)
            state = result.stdout.strip()
            if state in {"inactive", "failed", "unknown"}:
                return
            time.sleep(5)
        raise TimeoutError("PCIe training service did not finish")

    def cold_boot(self) -> str:
        old_boot = self.ensure_online(wake=True)
        try:
            self.ssh("sudo -n poweroff", timeout=15, allow_failure=True)
        except subprocess.TimeoutExpired:
            pass
        deadline = time.monotonic() + 30
        powered_off = False
        while time.monotonic() < deadline:
            current = self.boot_id()
            if current is None:
                powered_off = True
                break
            if current != old_boot:
                raise RuntimeError("boot ID changed before the host went offline")
            time.sleep(2)
        if not powered_off:
            raise TimeoutError("host did not power off")

        deadline = time.monotonic() + self.args.boot_timeout
        while time.monotonic() < deadline:
            self.send_wol()
            time.sleep(5)
            current = self.boot_id()
            if current and current != old_boot:
                self.wait_driver_idle()
                return current
        raise TimeoutError("WoL did not start the host")

    def warm_reboot(self) -> str:
        old_boot = self.ensure_online(wake=False)
        try:
            self.ssh("sudo -n reboot", timeout=15, allow_failure=True)
        except subprocess.TimeoutExpired:
            pass
        deadline = time.monotonic() + self.args.boot_timeout
        while time.monotonic() < deadline:
            current = self.boot_id()
            if current and current != old_boot:
                self.wait_driver_idle()
                return current
            time.sleep(5)
        raise TimeoutError("host did not return after warm reboot")

    def reboot(self, mode: str) -> str:
        return self.cold_boot() if mode == "cold" else self.warm_reboot()


def run_local_python(args: argparse.Namespace, values: list[str]) -> None:
    result = subprocess.run([sys.executable, str(Path(__file__).with_name("sm_tpc_lab.py")), *values])
    if result.returncode != 0:
        raise RuntimeError(f"sm_tpc_lab.py exited with {result.returncode}")


def remote_collect(
    host: RemoteHost,
    remote_tool: str,
    remote_plan: str,
    remote_results: str,
    opencl_binary: str,
    local_results: Path,
    mask: int,
) -> dict:
    command = (
        f"python3 {remote_tool} collect --plan {remote_plan} --mask 0x{mask:02x} "
        f"--opencl-benchmark {opencl_binary} --results {remote_results} --loader-log /boot/efi/loader.log"
    )
    completed = host.ssh(command, timeout=300, allow_failure=True)
    if completed.returncode not in (0, 1) or not completed.stdout.strip():
        raise RuntimeError(completed.stderr or "collector failed")
    evidence = json.loads(completed.stdout)
    host.download(remote_results, local_results)
    results = lab.read_json(local_results)
    if not results.get("records"):
        raise RuntimeError("collector wrote no result records")
    if results["records"][-1] != evidence or evidence["mask"] != mask:
        raise RuntimeError("stale collector result")
    if evidence["pass"] and evidence["boot_id"] != host.boot_id():
        raise RuntimeError("collector boot ID mismatch")
    return evidence


def command_scan(args: argparse.Namespace) -> None:
    bdf = normalize_bdf(args.bdf)
    if not 1 <= args.max_candidates <= 63:
        raise ValueError("use the profile command to restore saved results")
    if args.reboot_mode != "cold":
        raise ValueError("warm reboots cannot reset a disabled GPC")
    if not args.host or not args.user or not args.wol_mac or not args.wol_broadcast:
        raise ValueError("specify host, user, wol-mac and wol-broadcast")
    make_magic_packet(args.wol_mac)
    if not re.fullmatch(r"[a-zA-Z0-9_-]+", args.user) or not re.fullmatch(r"[a-zA-Z0-9.-]+", args.host):
        raise ValueError("invalid SSH destination")
    args.remote_root = args.remote_root or f"/home/{args.user}/tmp/sm-tpc-lab-auto"
    for path in (args.remote_root, args.opencl_benchmark):
        if not re.fullmatch(r"/[a-zA-Z0-9_./-]+", path):
            raise ValueError("use absolute Linux paths without spaces")
    result_sets = [lab.read_json(Path(path)) for path in args.existing_results]
    if any(p["bdf"] == bdf for p in lab.best_passing_profiles(result_sets)):
        raise ValueError("existing results must refer to other cards")

    timestamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    out_dir = Path(args.out_dir or f"sm-tpc-scan-{timestamp}").resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    remote_run = f"{args.remote_root.rstrip('/')}/{timestamp}"
    remote_tools = f"{remote_run}/tools"
    remote_plan = f"{remote_run}/plan.json"
    remote_results = f"{remote_run}/results.json"
    host = RemoteHost(args)

    host.ensure_online(wake=args.reboot_mode == "cold")

    host.ssh(f"test -x {args.opencl_benchmark} && command -v clinfo && sudo -n true && mkdir -p {remote_tools}")
    for name in ("sm_tpc_lab.py", "smid_census.py", "sm_tpc_common.py"):
        host.upload(Path(__file__).with_name(name), f"{remote_tools}/{name}")
    template = out_dir / "tx.ini.template"
    host.download("/boot/efi/tx.ini", template)

    print(f"Original EFI profile: {template}", flush=True)
    baseline_config = out_dir / "tx.ini.baseline"
    baseline_config.write_text(
        lab.make_tx_ini(template.read_text(encoding="utf-8"), [{"bdf": bdf, "gpc": args.gpc, "mask": 0}]),
        encoding="utf-8",
    )
    remote_candidate = f"{remote_run}/tx.ini.candidate"
    host.upload(baseline_config, remote_candidate)
    host.ssh(f"sudo -n cp {remote_candidate} /boot/efi/tx.ini && sync")
    boot_id = host.reboot(args.reboot_mode)

    census_result = host.ssh(f"python3 {remote_tools}/smid_census.py --bdf {bdf}", timeout=90)
    census = json.loads(census_result.stdout)
    card = next((row for row in census.get("cards", []) if normalize_bdf(row["bdf"]) == bdf), None)
    if card is None or card["reported_sm_count"] != card["observed_sm_count"]:
        raise RuntimeError("baseline SM-ID census did not cover the target card")
    baseline_sms = int(card["reported_sm_count"])

    plan_dir = out_dir / "plan"
    run_local_python(
        args,
        [
            "plan",
            "--bdf",
            bdf,
            "--gpc",
            str(args.gpc),
            "--baseline-sms",
            str(baseline_sms),
            "--template",
            str(template),
            "--out-dir",
            str(plan_dir),
        ],
    )
    plan_path = plan_dir / "plan.json"
    host.upload(plan_path, remote_plan)
    local_results = out_dir / "results.json"
    baseline = remote_collect(
        host, f"{remote_tools}/sm_tpc_lab.py", remote_plan, remote_results,
        args.opencl_benchmark, local_results, 0
    )
    if not baseline.get("pass"):
        raise RuntimeError("all-off baseline did not pass census and OpenCL checks")

    plan = lab.read_json(plan_path)
    masks = [int(item["mask"]) for item in plan["masks"] if int(item["mask"]) > 0]
    best_mask = 0
    tested = 0
    for mask in masks[:args.max_candidates]:
        candidate = out_dir / f"tx.ini.mask-{mask:02x}"
        profile = {"bdf": bdf, "gpc": args.gpc, "mask": mask}
        candidate.write_text(
            lab.make_tx_ini(template.read_text(encoding="utf-8"), [profile]),
            encoding="utf-8",
        )
        host.upload(candidate, remote_candidate)
        host.ssh(f"sudo -n cp {remote_candidate} /boot/efi/tx.ini && sync")
        boot_id = host.reboot(args.reboot_mode)
        record = remote_collect(
            host, f"{remote_tools}/sm_tpc_lab.py", remote_plan, remote_results,
            args.opencl_benchmark, local_results, mask
        )
        tested += 1
        print(f"mask 0x{mask:02x}: {'PASS' if record.get('pass') else 'FAIL'} boot={boot_id}", flush=True)
        if record.get("pass"):
            best_mask = mask
            break

    result_sets.append(lab.read_json(local_results))
    profiles = lab.best_passing_profiles(result_sets)
    if not profiles:
        raise RuntimeError("no passing profile exists after the scan")
    final_ini = out_dir / "tx.ini.final"
    final_ini.write_text(lab.make_tx_ini(template.read_text(encoding="utf-8"), profiles), encoding="utf-8")
    host.upload(final_ini, remote_candidate)
    host.ssh(f"sudo -n cp {remote_candidate} /boot/efi/tx.ini && sync")
    boot_id = host.reboot(args.reboot_mode)
    final_record = remote_collect(
        host, f"{remote_tools}/sm_tpc_lab.py", remote_plan, remote_results,
        args.opencl_benchmark, local_results, best_mask
    )
    if not final_record.get("pass"):
        raise RuntimeError("final profile did not pass verification")

    print(f"target {bdf} GPC{args.gpc}: selected mask 0x{best_mask:02x}")
    print(f"tested {tested} non-empty masks; final boot {boot_id}")
    print(f"results: {local_results}")
    print(f"profile: {final_ini}")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bdf", required=True)
    parser.add_argument("--gpc", required=True, type=int)
    parser.add_argument("--opencl-benchmark", required=True, help="remote OpenCL-Benchmark v2.1 binary")
    parser.add_argument("--host", default=None)
    parser.add_argument("--user", default=None)
    parser.add_argument("--ssh-key", default=str(Path.home() / ".ssh" / "servers"))
    parser.add_argument("--ssh", default=default_program("ssh"))
    parser.add_argument("--scp", default=default_program("scp"))
    parser.add_argument("--wol-mac", default=None)
    parser.add_argument("--wol-broadcast", default=None)
    parser.add_argument("--wol-port", type=int, default=9)
    parser.add_argument("--boot-timeout", type=int, default=240)
    parser.add_argument("--reboot-mode", choices=("cold", "warm"), default="warm")
    parser.add_argument("--remote-root", default=None)
    parser.add_argument("--out-dir")
    parser.add_argument("--max-candidates", type=int, default=63)
    parser.add_argument("--existing-results", nargs="*", default=[])
    parser.set_defaults(run=command_scan)
    return parser


def main() -> None:
    args = build_parser().parse_args()
    args.run(args)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError, TimeoutError, subprocess.SubprocessError) as error:
        print(f"error: {error}", file=sys.stderr)
        raise SystemExit(2) from error
