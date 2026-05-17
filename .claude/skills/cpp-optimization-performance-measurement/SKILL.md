---
name: cpp-optimization-performance-measurement
description: >
  Builds the current C++ code with profiling flags, runs it under performance
  counters, and saves timing and cache-miss metrics to performance_measurement_results.json. Use
  at the start of every OODA iteration to establish the current performance
  baseline before generating hypotheses. Requires target_environment_profile.json from the
  cpp-optimization-target-environment-discovery skill.
compatibility: Requires bash, gcc/g++, make. perf recommended; /usr/bin/time and valgrind used as fallback.
metadata:
  ooda-phase: observe
  version: "1.1"
allowed-tools: Bash Read Write
---

# O2 — Performance Measurement

Run **every iteration**, immediately after checking out / modifying code.
Writes `performance_measurement_results.json`. Reads `target_environment_profile.json`.

## Inputs
- `iteration.txt` — current iteration number (read at Step 0)
- `target_environment_profile.json` (from cpp-optimization-target-environment-discovery)
- Source directory (e.g. `./src/`)

---

## Steps

### 0. Read iteration counter and capture timestamp
Run this before anything else. Both values are written into the output JSON
and used to correlate this file with the matching roofline, hypotheses, and
decision files for the same iteration.

```bash
ITER=$(cat iteration.txt 2>/dev/null || echo 0)
TIMESTAMP=$(date -Iseconds)
echo "Iteration: ${ITER}  |  Timestamp: ${TIMESTAMP}"
```

`iteration.txt` is initialised to `0` at project start and incremented by
`cpp-optimization-code-transformation` at the end of each iteration.
If the file is missing, default to `0` and note it in the output JSON.

### 1. Build with profiling flags
```bash
make clean
CXXFLAGS="-O3 -march=native -g -fno-omit-frame-pointer" make -j$(nproc)
```
Record the exact compile flags in `performance_measurement_results.json`.
Set `threads` to 1 if `-fopenmp` is absent from the compile flags, or to
`$(nproc)` (or the value of `OMP_NUM_THREADS`) if OpenMP is enabled.

### 2. Choose a representative input
Pick an input size/configuration such that the run takes at least 3 seconds.
Quick sweep to find the right scale:
```bash
# Adapt arguments to the project's CLI:
for arg in small medium large xlarge; do
  time ./binary $arg
done
```

### 3. Wall-clock time (always available)
```bash
N=1024
for i in 1 2 3; do
  taskset -c 0 /usr/bin/time -v ./binary 2>&1 | tee run_$i.txt
done
```
Compute mean and stddev of elapsed seconds.

GFLOP/s = (2 × N³) / (elapsed_s × 1e9)  ← for matmul; adapt formula to the actual operation count of the target code

### 4. Hardware counters (if target_environment_profile.json has_hw_counters=true)
```bash
perf stat -e cycles,instructions,cache-misses,cache-references,\
L1-dcache-loads,L1-dcache-load-misses,LLC-loads,LLC-load-misses \
./binary 2>&1 | tee perf_stat.txt
```
Key ratios:
- IPC = instructions / cycles
- L1 miss rate = L1-dcache-load-misses / L1-dcache-loads
- LLC miss rate = LLC-load-misses / LLC-loads

### 5. Fallback: valgrind cachegrind (if has_hw_counters=false)
```bash
valgrind --tool=cachegrind \
  --I1=32768,8,64 --D1=32768,8,64 --LL=12582912,12,64 \
  --cachegrind-out-file=cachegrind.out \
  ./binary       # use a small input — valgrind is ~50× slower
cg_annotate cachegrind.out
```

### 6. Write performance_measurement_results.json
Use `${ITER}` and `${TIMESTAMP}` captured in Step 0.
```json
{
  "iteration": "${ITER}",
  "timestamp": "${TIMESTAMP}",
  "compile_flags": "-O3 -march=native -g -fno-omit-frame-pointer",
  "threads": 1,
  "N": 1024,
  "elapsed_s_mean": 1.42,
  "elapsed_s_stddev": 0.03,
  "GFLOPS": 1.52,
  "IPC": null,
  "L1_miss_rate": null,
  "LLC_miss_rate": null,
  "notes": "baseline naive triple loop"
}
```
`threads` is the number of OpenMP threads used (1 for single-threaded, >1 for
parallel). The cpp-optimization-roofline skill uses this to select the correct
memory bandwidth ceiling (`peak_membw_1core_GBs` vs `peak_membw_allcore_GBs`)
from `target_environment_profile.json`.

---

## Notes
- Always `make clean` before measuring to avoid stale objects.
- Pin to one core (`taskset -c 0`) to reduce scheduling noise.
- Disable turbo boost for reproducibility if you have root:
  `echo 1 | sudo tee /sys/devices/system/cpu/intel_pstate/no_turbo`
- `GFLOPS` is the primary progress metric across iterations.
