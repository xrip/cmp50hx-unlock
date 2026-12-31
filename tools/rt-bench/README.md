# CMP 50HX RT functional probe and benchmarks

Headless Vulkan ray-query probe/benchmark and automation for the official
Blender Open Data benchmark. Activation details and the comparative RT
performance table live in [`docs/RT_UNLOCK.md`](../../docs/RT_UNLOCK.md#performance-benchmarks).

## Requirements

- CMP 50HX (`10de:1e09`) with the production RT/TTU activation active
  (`OPT_SM_TTU_EN=1` after boot).
- Root for the probe modes that read `resource0+0x21168` (the guard refuses to
  submit ray work when bit 0 is not 1).
- `gcc`, Vulkan loader/headers (`libvulkan-dev`), `glslangValidator`
  (`glslang-tools`), `python3`, `nvidia-smi`.
- For the Blender benchmark: the official
  [Blender Benchmark Launcher CLI](https://download.blender.org/release/BlenderBenchmark2.0/launcher/)
  plus downloaded Blender 4.2.0 and the `monster`, `junkshop`, `classroom`
  scenes.

## Build

```bash
cd tools/rt-bench
./build.sh
```

`build.sh` compiles `build/vk_rt_bench` with `-Wall -Wextra -Werror` and the
two SPIR-V shaders. `control.comp` is a plain compute shader; `rayquery.comp`
casts one ray through a single-triangle TLAS and one ray away from it, checking
the expected intersection type.

## Functional check

```bash
sudo ./verify.sh
```

Runs `control`, `ray` (one hit + one miss) and `stress` (3 rounds of
51,200 hits + 51,200 misses) on every CMP 50HX and exits non-zero on any
failure or if no card is found. The probe selects each GPU by both PCI BDF and
Vulkan device UUID.

## Microbenchmark

```bash
sudo ./bench.sh --out /tmp/cmp50hx-rt-bench
```

`bench` mode does 3 warmup rounds and 5 measured rounds of 500 dispatches ×
4096 invocations × 2 rays per dispatch (20,480,000 rays per invocation of the
program). `bench.sh` runs three independent invocations per GPU and reports
median Mray/s per invocation, the median of those medians, and their max/min
ratio. If any card's ratio is above 1.10 it automatically adds two more
invocations (up to five) and reports the actual spread. Output is
`summary.json` plus per-invocation logs in the output directory.

The microbenchmark measures ray-query throughput for a trivial single-triangle
TLAS with atomic counters. It is a regression/stability check for the RT
pipeline, not a path-tracing or game performance score.

## Official Blender Benchmark (RT reference comparison)

The launcher is not bundled here. Download the official Linux CLI and run as
root so the cache lives under `/root`:

```bash
sudo bash
mkdir -p /root/rt-bench-tools && cd /root/rt-bench-tools
curl -fsSL -o bench.tar.gz \
  https://download.blender.org/release/BlenderBenchmark2.0/launcher/benchmark-launcher-cli-3.3.0-linux.tar.gz
tar -xzf bench.tar.gz
./benchmark-launcher-cli blender download 4.2.0
./benchmark-launcher-cli scenes --blender-version 4.2.0 download \
  monster junkshop classroom
```

Then run all three GPUs one at a time:

```bash
cd /path/to/cmp50hx-unlock/tools/rt-bench
sudo ./blender_bench.sh \
  --launcher /root/rt-bench-tools/benchmark-launcher-cli \
  --version 4.2.0 --out /tmp/cmp50hx-blender-bench
```

For each card the wrapper sets `CUDA_VISIBLE_DEVICES` to that card's UUID,
checks that the device listing contains `NVIDIA CMP 50HX` with type `OPTIX`,
runs `benchmark --device-type OPTIX --json monster junkshop classroom` without
`--submit`, and saves raw output. `parse_blender.py` extracts each scene's
`samples_per_minute`; the summary Score is the sum of the three scenes, which
matches the Blender Open Data definition. If OptiX is not exposed for the
card, the wrapper fails instead of substituting CUDA results.
