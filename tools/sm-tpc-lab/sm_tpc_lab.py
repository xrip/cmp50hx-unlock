#!/usr/bin/env python3
"""Build and check repeatable CMP50HX TPC screening profiles."""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

from sm_tpc_common import normalize_bdf

SCHEMA = "cmp50hx-sm-screen/2"


def parse_mask(value: str) -> int:
    mask = int(value, 0)
    if mask < 0 or mask > 0x3F:
        raise ValueError("TPC mask must be in the range 0x00..0x3f")
    return mask


def ordered_masks() -> list[int]:
    return sorted(range(64), key=lambda mask: (-mask.bit_count(), mask))


def tpc_tokens(gpc: int, mask: int) -> list[str]:
    return [f"GPC{gpc}.TPC{tpc}" for tpc in range(6) if mask & (1 << tpc)]


def make_tx_ini(template: str, profiles: list[dict[str, int | str]]) -> str:
    if not profiles:
        raise ValueError("at least one card profile is required")

    seen: set[tuple[str, int]] = set()
    bdfs: set[str] = set()
    gpcs: set[int] = set()
    tpcs: set[str] = set()
    locks: set[str] = set()
    shared_masks = {}
    for profile in profiles:
        bdf = normalize_bdf(str(profile["bdf"]))
        gpc = int(profile["gpc"])
        mask = parse_mask(str(profile["mask"]))
        if gpc < 0 or gpc > 5:
            raise ValueError("TU102 GPC index must be in the range 0..5")
        if shared_masks.setdefault(gpc, mask) != mask:
            raise ValueError(f"NVUU cannot apply different masks for GPC{gpc} in one profile")
        key = (bdf, gpc)
        if key in seen:
            raise ValueError(f"duplicate profile for {bdf} GPC{gpc}")
        seen.add(key)
        bdfs.add(bdf)
        if mask:
            gpcs.add(gpc)
            tpcs.update(tpc_tokens(gpc, mask))
        lock_mask = parse_mask(str(profile.get("lock_mask", 0)))
        if lock_mask & mask:
            raise ValueError(f"unlock and lock masks overlap for {bdf} GPC{gpc}")
        locks.update(tpc_tokens(gpc, lock_mask))

    activation_keys = {"select_bdf", "gpc_unlock", "tpc_unlock", "tpc_lock"}
    kept = []
    for line in template.splitlines():
        key, separator, _ = line.partition("=")
        if separator and key.strip().lower() in activation_keys:
            continue
        kept.append(line)

    while kept and not kept[-1].strip():
        kept.pop()
    output = kept + ["", f"select_bdf = {','.join(sorted(bdfs))}"]
    if gpcs:
        output.append("gpc_unlock = " + ",".join(f"GPC{gpc}" for gpc in sorted(gpcs)))
    output.append("tpc_unlock = " + ",".join(["all-off"] + sorted(tpcs)))
    if locks:
        output.append("tpc_lock = " + ",".join(sorted(locks)))
    return "\n".join(output) + "\n"


def classify_evidence(
    bdf: str,
    expected_sms: int,
    census: dict | None,
    opencl_result: dict,
    kernel_text: str,
) -> dict:
    canonical_bdf = normalize_bdf(bdf)
    cards = [] if census is None else census.get("cards", [])
    card = next(
        (row for row in cards if normalize_bdf(row.get("bdf", "")) == canonical_bdf),
        None,
    )
    reported = None if card is None else card.get("reported_sm_count")
    observed = None if card is None else card.get("observed_sm_count")
    sm_ids = [] if card is None else card.get("sm_ids", [])
    census_pass = (
        0 < expected_sms <= 72
        and reported == expected_sms
        and observed == expected_sms
        and len(sm_ids) == len(set(sm_ids)) == expected_sms
    )
    benchmark_pass = (
        opencl_result.get("pass") is True
        and opencl_result.get("compute_units") == expected_sms
        and opencl_result.get("clinfo_compute_units") == expected_sms
        and isinstance(opencl_result.get("fp32_tflops"), (int, float))
        and opencl_result["fp32_tflops"] > 0
    )
    pci_function = canonical_bdf[:-2]
    xid_lines = [
        line for line in kernel_text.splitlines()
        if f"NVRM: Xid (PCI:{pci_function})" in line
    ]
    return {
        "bdf": canonical_bdf,
        "expected_sms": expected_sms,
        "reported_sms": reported,
        "observed_sms": observed,
        "census_pass": census_pass,
        "opencl_pass": benchmark_pass,
        "opencl_compute_units": opencl_result.get("compute_units"),
        "opencl_fp32_tflops": opencl_result.get("fp32_tflops"),
        "opencl_device_id": opencl_result.get("device_id"),
        "xid_count": len(xid_lines),
        "xid_lines": xid_lines,
        "pass": census_pass and benchmark_pass and not xid_lines,
    }


def read_json(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def write_json(path: Path, value: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def best_passing_profiles(result_sets: list[dict]) -> list[dict[str, int | str]]:
    best: dict[tuple[str, int], dict] = {}
    for results in result_sets:
        if results.get("schema") != SCHEMA:
            raise ValueError("unsupported result schema")
        for record in results.get("records", []):
            if not record.get("pass"):
                continue
            key = (normalize_bdf(record["bdf"]), int(record["gpc"]))
            current = best.get(key)
            record_mask = int(record["mask"])
            current_mask = None if current is None else int(current["mask"])
            if current is None or (
                record_mask.bit_count() > current_mask.bit_count()
                or (record_mask.bit_count() == current_mask.bit_count() and record_mask < current_mask)
            ):
                best[key] = record
    return [
        {"bdf": bdf, "gpc": gpc, "mask": int(record["mask"])}
        for (bdf, gpc), record in sorted(best.items())
    ]


def load_plan(path: Path) -> dict:
    plan = read_json(path)
    if plan.get("schema") != SCHEMA:
        raise ValueError(f"unsupported plan schema: {plan.get('schema')}")
    return plan


def command_plan(args: argparse.Namespace) -> None:
    target = {
        "bdf": normalize_bdf(args.bdf),
        "gpc": args.gpc,
        "baseline_sms": args.baseline_sms,
    }
    if target["gpc"] < 0 or target["gpc"] > 5:
        raise ValueError("TU102 GPC index must be in the range 0..5")
    if target["baseline_sms"] < 0 or target["baseline_sms"] > 72:
        raise ValueError("baseline SM count must be in the range 0..72")
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    template_name = "tx.ini.template"
    (out_dir / template_name).write_text(
        Path(args.template).read_text(encoding="utf-8"), encoding="utf-8"
    )
    plan = {
        "schema": SCHEMA,
        "target": target,
        "template_file": template_name,
        "masks": [
            {
                "mask": mask,
                "tpcs": tpc_tokens(target["gpc"], mask),
                "expected_sms": target["baseline_sms"] + 2 * mask.bit_count(),
            }
            for mask in ordered_masks()
        ],
    }
    path = out_dir / "plan.json"
    write_json(path, plan)
    print(f"wrote {path} with {len(plan['masks'])} masks")


def command_candidate(args: argparse.Namespace) -> None:
    plan_path = Path(args.plan)
    plan = load_plan(plan_path)
    mask = parse_mask(args.mask)
    target = plan["target"]
    template = (plan_path.parent / plan["template_file"]).read_text(encoding="utf-8")
    profile = {**target, "mask": mask}
    output = make_tx_ini(template, [profile])
    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(output, encoding="utf-8")
    print(f"wrote {out_path} for {target['bdf']} GPC{target['gpc']} mask=0x{mask:02x}")


def parse_clinfo_devices(text: str) -> dict[str, dict[str, int]]:
    starts = list(re.finditer(r"(?m)^  Device Name\s+", text))
    devices = {}
    bdf_pattern = re.compile(
        r"(?m)^\s*Device PCI bus info \(KHR\)\s+[^,]+,\s*"
        r"([0-9a-fA-F]{1,8}:[0-9a-fA-F]{1,2}:[0-9a-fA-F]{1,2}\.[0-7])\s*$"
    )
    compute_units_pattern = re.compile(r"(?m)^\s*Max compute units\s+(\d+)\s*$")
    for device_id, start in enumerate(starts):
        end = starts[device_id + 1].start() if device_id + 1 < len(starts) else len(text)
        block = text[start.start():end]
        bdf_match = bdf_pattern.search(block)
        compute_units_match = compute_units_pattern.search(block)
        if bdf_match and compute_units_match:
            devices[normalize_bdf(bdf_match.group(1))] = {
                "device_id": device_id,
                "compute_units": int(compute_units_match.group(1)),
            }
    return devices


def parse_opencl_benchmark(text: str, expected_device_id: int) -> dict:
    normalized = text.replace("\r", "\n")
    device_ids = [
        int(value)
        for value in re.findall(r"(?m)^\|\s*Device ID\s*\|\s*(\d+)\s*\|\s*$", normalized)
    ]
    compute_units_match = re.search(
        r"(?m)^\|\s*Compute Units\s*\|\s*(\d+)\s+at\s+", normalized
    )
    fp32_match = re.search(
        r"(?m)^\|\s*FP32\s+Compute.*?\b([0-9]+(?:\.[0-9]+)?)\s+TFLOPs/s\b",
        normalized,
    )
    compiled = "Info: OpenCL C code successfully compiled." in normalized
    device_match = device_ids == [expected_device_id]
    return {
        "device_id": expected_device_id,
        "compute_units": None if compute_units_match is None else int(compute_units_match.group(1)),
        "fp32_tflops": None if fp32_match is None else float(fp32_match.group(1)),
        "pass": device_match and compiled and compute_units_match is not None and fp32_match is not None,
    }


def run_opencl_benchmark(bdf: str, binary: str) -> tuple[dict, str, str]:
    clinfo_run = subprocess.run(
        ["clinfo"], capture_output=True, text=True, timeout=30
    )
    if clinfo_run.returncode != 0:
        raise RuntimeError(clinfo_run.stderr.strip() or "clinfo failed")
    devices = parse_clinfo_devices(clinfo_run.stdout)
    if bdf not in devices:
        raise RuntimeError(f"clinfo did not report PCI bus information for {bdf}")
    device = devices[bdf]
    command = [binary, str(device["device_id"])]
    try:
        benchmark_run = subprocess.run(
            command, capture_output=True, text=True, timeout=180
        )
        output = benchmark_run.stdout + benchmark_run.stderr
        exit_code = benchmark_run.returncode
    except subprocess.TimeoutExpired as error:
        stdout = error.stdout.decode() if isinstance(error.stdout, bytes) else error.stdout or ""
        stderr = error.stderr.decode() if isinstance(error.stderr, bytes) else error.stderr or ""
        output = stdout + stderr
        exit_code = 124
    result = parse_opencl_benchmark(output, device["device_id"])
    result["clinfo_compute_units"] = device["compute_units"]
    result["exit_code"] = exit_code
    if exit_code != 0:
        result["pass"] = False
        result["error"] = f"OpenCL-Benchmark exited with {exit_code}"
    return result, clinfo_run.stdout, output


def run_census(bdf: str) -> subprocess.CompletedProcess:
    command = [sys.executable, str(Path(__file__).with_name("smid_census.py")), "--bdf", bdf]
    try:
        return subprocess.run(command, capture_output=True, text=True, timeout=30)
    except subprocess.TimeoutExpired as error:
        stdout = error.stdout.decode() if isinstance(error.stdout, bytes) else error.stdout or ""
        stderr = error.stderr.decode() if isinstance(error.stderr, bytes) else error.stderr or ""
        return subprocess.CompletedProcess(
            command,
            124,
            stdout,
            stderr or "SM-ID census timed out after 30 seconds",
        )


def verified_mask(log: str, bdf: str, gpc: int) -> int | None:
    # A matching SM total can hide a different physical TPC layout.
    sections = re.split(r"TX: ===== target \d+/\d+: 10de:[0-9a-fA-F]{4} @ (\S+) =====", log)
    for index in range(len(sections) - 2, 0, -2):
        device, section = sections[index:index + 2]
        if normalize_bdf(device) != normalize_bdf(bdf):
            continue
        match = re.search(
            r"POST-FLR-TU10X: GPC-TPO EN_SW=0x1 STAT_GPC=(0x[0-9a-f]+).*?"
            r"STATUS_TPC=\[([0-9a-fx,]+)\]", section
        )
        if not match or "POST-FLR-TU10X: GPC-TPO VERIFIED" not in section[match.end():]:
            return None
        rows = match[2].split(",")
        if not 0 <= gpc < 6 or len(rows) < 6 or int(match[1], 16) & (1 << gpc):
            return None
        if not re.fullmatch(r"0x[0-9a-f]+", rows[gpc]):
            return None
        disabled = int(rows[gpc], 16)
        return disabled ^ 0x3F if disabled <= 0x3F else None
    return None


def command_collect(args: argparse.Namespace) -> None:
    plan = load_plan(Path(args.plan))
    target = plan["target"]
    bdf = target["bdf"]
    mask = parse_mask(args.mask)
    expected_sms = target["baseline_sms"] + 2 * mask.bit_count()
    artifacts = Path(args.results).parent / f"{bdf.replace(':', '-')}-gpc{target['gpc']}-mask{mask:02x}"
    artifacts.mkdir(parents=True, exist_ok=True)

    census_run = run_census(bdf)
    census = None
    if census_run.returncode == 0:
        try:
            census = json.loads(census_run.stdout)
        except json.JSONDecodeError:
            pass
    (artifacts / "census.json").write_text(
        json.dumps(census, indent=2) + "\n" if census is not None else census_run.stdout,
        encoding="utf-8",
    )
    (artifacts / "census.stderr.log").write_text(census_run.stderr, encoding="utf-8")

    opencl_result = {"pass": False}
    opencl_error = ""
    clinfo_text = ""
    opencl_text = ""
    if census is None:
        opencl_error = "SM-ID census did not complete; OpenCL-Benchmark skipped"
    else:
        try:
            opencl_result, clinfo_text, opencl_text = run_opencl_benchmark(
                bdf, args.opencl_benchmark
            )
            if opencl_result.get("error"):
                opencl_error = opencl_result["error"]
            elif opencl_result.get("exit_code") != 0:
                opencl_error = f"OpenCL-Benchmark exited with {opencl_result.get('exit_code')}"
            elif not opencl_result.get("pass"):
                opencl_error = "OpenCL-Benchmark did not return a valid FP32 result"
        except (OSError, subprocess.SubprocessError, RuntimeError) as error:
            opencl_error = str(error)
    (artifacts / "clinfo.log").write_text(clinfo_text, encoding="utf-8")
    (artifacts / "opencl-benchmark.log").write_text(opencl_text, encoding="utf-8")

    kernel_text = ""
    kernel_error = ""
    kernel_available = False
    try:
        kernel_run = subprocess.run(
            ["sudo", "-n", "journalctl", "-k", "-b", "--no-pager"],
            capture_output=True,
            text=True,
            timeout=30,
        )
        if kernel_run.returncode == 0:
            kernel_text = kernel_run.stdout
            kernel_available = True
        else:
            kernel_error = kernel_run.stderr.strip() or f"journalctl exited with {kernel_run.returncode}"
    except (OSError, subprocess.SubprocessError) as error:
        kernel_error = str(error)
    (artifacts / "kernel.log").write_text(kernel_text, encoding="utf-8")

    evidence = classify_evidence(bdf, expected_sms, census, opencl_result, kernel_text)
    if args.loader_log and mask:
        log = Path(args.loader_log).read_text(encoding="utf-8", errors="replace")
        evidence["post_flr_mask"] = verified_mask(log, bdf, target["gpc"])
        evidence["pass"] &= evidence["post_flr_mask"] == mask
    evidence["pass"] = evidence["pass"] and not opencl_error and kernel_available
    evidence.update(
        {
            "gpc": target["gpc"],
            "mask": mask,
            "boot_id": None if census is None else census.get("boot_id"),
            "artifacts": str(artifacts),
            "census_error": census_run.stderr.strip() if census_run.returncode else "",
            "opencl_error": opencl_error,
            "kernel_error": kernel_error,
            "kernel_log_available": kernel_available,
        }
    )
    results_path = Path(args.results)
    if results_path.exists():
        results = read_json(results_path)
        if results.get("schema") != SCHEMA:
            raise ValueError(f"unsupported result schema: {results.get('schema')}")
    else:
        results = {"schema": SCHEMA, "records": []}
    results["records"].append(evidence)
    write_json(results_path, results)
    print(json.dumps(evidence, indent=2))
    if not evidence["pass"]:
        raise SystemExit(1)


def command_profile(args: argparse.Namespace) -> None:
    result_sets = []
    for path_text in args.results:
        results = read_json(Path(path_text))
        if results.get("schema") != SCHEMA:
            raise ValueError(f"unsupported result schema in {path_text}")
        result_sets.append(results)
    profiles = best_passing_profiles(result_sets)
    if not profiles:
        raise ValueError("no passing profile exists in the result files")
    output = make_tx_ini(Path(args.template).read_text(encoding="utf-8"), profiles)
    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(output, encoding="utf-8")
    print("selected profiles:")
    for profile in profiles:
        print(
            f"  {profile['bdf']} GPC{profile['gpc']} mask=0x{profile['mask']:02x} "
            f"({profile['mask'].bit_count() * 2} SM)"
        )
    print(f"wrote {out_path}")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)

    plan = commands.add_parser("plan", help="write all 64 TPC masks in descending size order")
    plan.add_argument("--bdf", required=True)
    plan.add_argument("--gpc", type=int, required=True)
    plan.add_argument("--baseline-sms", type=int, required=True)
    plan.add_argument("--template", required=True, help="all-off tx.ini template")
    plan.add_argument("--out-dir", required=True)
    plan.set_defaults(run=command_plan)

    candidate = commands.add_parser("candidate", help="write one candidate tx.ini")
    candidate.add_argument("--plan", required=True)
    candidate.add_argument("--mask", required=True)
    candidate.add_argument("--out", required=True)
    candidate.set_defaults(run=command_candidate)

    collect = commands.add_parser("collect", help="run SM-ID census, OpenCL-Benchmark, and Xid checks")
    collect.add_argument("--plan", required=True)
    collect.add_argument("--loader-log", help="require matching physical TPCs after FLR for nonzero masks")
    collect.add_argument("--mask", required=True)
    collect.add_argument("--opencl-benchmark", required=True)
    collect.add_argument("--results", required=True)
    collect.set_defaults(run=command_collect)

    profile = commands.add_parser("profile", help="write one multi-card tx.ini from passing masks")
    profile.add_argument("--template", required=True)
    profile.add_argument("--results", nargs="+", required=True)
    profile.add_argument("--out", required=True)
    profile.set_defaults(run=command_profile)
    return parser


def main() -> None:
    args = build_parser().parse_args()
    args.run(args)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, json.JSONDecodeError, subprocess.SubprocessError) as error:
        print(f"error: {error}", file=sys.stderr)
        raise SystemExit(2) from error
