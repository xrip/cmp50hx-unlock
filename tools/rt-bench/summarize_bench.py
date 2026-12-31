#!/usr/bin/env python3
"""Summarize vk_rt_bench bench-output logs from one or more GPUs."""
import datetime
import json
import pathlib
import re
import statistics
import sys

STABLE_LIMIT = 1.10


def load_invocations(out_dir, tag):
    invocations = []
    for path in sorted(out_dir.glob(f"{tag}-inv*.log")):
        payload = None
        for line in path.read_text(errors="replace").splitlines():
            if line.startswith("BENCH_JSON "):
                payload = json.loads(line[len("BENCH_JSON "):])
        if payload is None or payload.get("errors") != 0:
            raise SystemExit(f"bad or missing BENCH_JSON in {path}")
        payload["source_log"] = path.name
        invocations.append(payload)
    return invocations


def main():
    if len(sys.argv) < 3:
        raise SystemExit("usage: summarize_bench.py OUT_DIR BDF=UUID [BDF=UUID ...]")
    out_dir = pathlib.Path(sys.argv[1])
    gpus = []
    all_stable = True
    for item in sys.argv[2:]:
        bdf, uuid = item.split("=", 1)
        tag = bdf.replace(":", "_")
        invs = load_invocations(out_dir, tag)
        if not invs:
            raise SystemExit(f"no invocations for {bdf}")
        medians = [float(x["median_mrays_per_s"]) for x in invs]
        median = statistics.median(medians)
        spread = max(medians) / min(medians) if min(medians) > 0 else 0.0
        stable = len(medians) >= 3 and spread <= STABLE_LIMIT
        all_stable = all_stable and stable
        gpus.append({
            "pci": bdf,
            "uuid": uuid,
            "invocations": [
                {
                    "median_mrays_per_s": x["median_mrays_per_s"],
                    "mrays_per_s": x["mrays_per_s"],
                    "ray_queries_total": x["ray_queries_total"],
                    "rays_per_round": x["rays_per_round"],
                    "groups": x["groups"],
                    "iterations": x["iterations"],
                    "warmup": x["warmup"],
                    "rounds": x["rounds"],
                    "source_log": x["source_log"],
                }
                for x in invs
            ],
            "invocation_medians_mrays_per_s": medians,
            "median_mrays_per_s": median,
            "spread_ratio": spread,
            "stable": stable,
        })
    summary = {
        "benchmark": "cmp50hx-vk-rayquery-microbench",
        "metric": "ray queries per second (one hit + one miss per invocation, atomics enabled)",
        "stability_limit_max_over_min": STABLE_LIMIT,
        "stable": all_stable,
        "generated_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "gpus": gpus,
    }
    text = json.dumps(summary, indent=2)
    (out_dir / "summary.json").write_text(text + "\n")
    print(text)
    sys.exit(0 if all_stable else 10)


if __name__ == "__main__":
    main()
