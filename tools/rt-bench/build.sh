#!/usr/bin/env bash
# Build the CMP 50HX Vulkan ray-query probe / microbenchmark.
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build

gcc -O2 -Wall -Wextra -Werror -Wno-missing-field-initializers \
    -o build/vk_rt_bench vk_rt_bench.c -lvulkan
glslangValidator -V --target-env vulkan1.2 control.comp -o build/control.spv
glslangValidator -V --target-env vulkan1.2 rayquery.comp -o build/rayquery.spv
sha256sum build/vk_rt_bench build/control.spv build/rayquery.spv
