#!/usr/bin/env python3
"""Parse one Blender Benchmark CLI --json log and compute the BOD Score."""
import json
import pathlib
import sys


def extract_results(text):
    decoder = json.JSONDecoder()
    candidates = []
    pos = 0
    while True:
        start = text.find("[", pos)
        if start < 0:
            break
        try:
            obj, end = decoder.raw_decode(text[start:])
        except json.JSONDecodeError:
            pos = start + 1
            continue
        if isinstance(obj, list) and obj and all(isinstance(x, dict) for x in obj):
            if any("scene" in x and ("stats" in x or "samples_per_minute" in x)
                   for x in obj):
                candidates.append(obj)
                pos = start + end
                continue
        pos = start + 1
    if not candidates:
        raise ValueError("no benchmark result JSON array found")
    return candidates[-1]


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: parse_blender.py RAW_LOG")
    path = pathlib.Path(sys.argv[1])
    text = path.read_text(errors="replace")
    items = extract_results(text)
    scenes = []
    for item in items:
        scene = item.get("scene")
        label = scene.get("label") if isinstance(scene, dict) else scene
        stats = item.get("stats", {}) or {}
        spm = stats.get("samples_per_minute")
        if spm is None:
            spm = item.get("samples_per_minute")
        if label is None or spm is None:
            raise ValueError(f"missing scene label or samples_per_minute in {item}")
        scenes.append({
            "scene": label,
            "samples_per_minute": float(spm),
            "render_time_s": stats.get("total_render_time"),
            "peak_memory_mb": stats.get("device_peak_memory"),
            "device_type": (item.get("device_info") or {}).get("device_type"),
            "devices": (item.get("device_info") or {}).get("compute_devices"),
            "blender_version": (item.get("blender_version") or {}).get("version"),
        })
    out = {
        "score": sum(s["samples_per_minute"] for s in scenes),
        "scenes": scenes,
        "source_log": path.name,
    }
    print(json.dumps(out, indent=2))


if __name__ == "__main__":
    main()
