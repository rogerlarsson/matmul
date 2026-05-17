---
name: cpp-optimization-roofline
description: >
  Computes roofline model ceilings (peak compute and memory bandwidth) for the
  host CPU and plots the current code's measured GFLOP/s and arithmetic
  intensity against those ceilings. Determines whether the code is compute-bound
  or memory-bound and quantifies the headroom to the hardware limit. Use every
  OODA iteration after cpp-optimization-performance-measurement to guide hypothesis generation.
  Writes roofline.json.
compatibility: Requires bash, gcc/g++. stream benchmark recommended for accurate memory bandwidth.
metadata:
  ooda-phase: observe
  version: "1.1"
allowed-tools: Bash Read Write
---

# O3 — Roofline Analysis

Run **every iteration**, after cpp-optimization-performance-measurement. Writes `roofline.json`.

## Inputs
- `iteration.txt` — current iteration number (read at Step 0)
- `target_environment_profile.json`
- `performance_measurement_results.json`

## Steps

### 0. Read iteration counter and capture timestamp
```bash
ITER=$(cat iteration.txt 2>/dev/null || echo 0)
TIMESTAMP=$(date -Iseconds)
echo "Iteration: ${ITER}  |  Timestamp: ${TIMESTAMP}"
```
Use `${ITER}` in the `iteration` field of `roofline.json` and `${TIMESTAMP}`
in an optional `timestamp` field. This ensures the roofline file is
unambiguously paired with the performance measurement from the same iteration.

## Background

```
Attainable GFLOP/s = min(Peak GFLOP/s,  Peak_BW_GBs × Arith_Intensity)
```
- **Arithmetic Intensity (AI)** = FLOP / byte of data traffic
- **Memory-bound**: AI < ridge point = Peak_GFLOP/Peak_BW
- **Compute-bound**: AI > ridge point

Arithmetic intensity depends on the application. Two examples:
```
Dense matmul (N×N double):
  FLOPs = 2 × N³
  AI_naive  ≈ N/12   (no cache reuse → memory-bound at small N)
  AI_blocked ≈ B/24  (block size B in L1 → compute-bound at large B)

Stencil (7-point, double):
  FLOPs ≈ 7 per cell
  AI   ≈ 7/8 ≈ 0.9 FLOP/byte  (always memory-bound)
```
For other kernels compute: AI = FLOPs_per_iteration / bytes_transferred_per_iteration.

---

## Steps

### 1. Peak compute throughput
```bash
cat > /tmp/peak_flops.cpp << 'EOF'
#include <chrono>
#include <cstdio>
int main() {
    const int N = 1<<26;
    double s = 1.0, a = 1.000001;
    auto t0 = std::chrono::high_resolution_clock::now();
    for (int i=0; i<N; i++) s = s*a + a;
    auto t1 = std::chrono::high_resolution_clock::now();
    double dt = std::chrono::duration<double>(t1-t0).count();
    printf("%.2f GFLOP/s (scalar estimate)\n", 2.0*N/dt/1e9);
    return (int)s & 0;
}
EOF
g++ -O3 -march=native -o /tmp/peak_flops /tmp/peak_flops.cpp && /tmp/peak_flops
```
Also look up the theoretical peak from CPU specs and record both.
Theoretical peak (DP) is more reliable for the roofline ceiling:
```
Peak GFLOP/s = cores × freq_GHz × FLOPs/cycle
```
(SSE=2, AVX=4, AVX2+FMA=8, AVX-512+FMA=16)

**Note:** The scalar benchmark above gives a low estimate (~1 FMA/cycle) and
will produce an over-optimistic `efficiency_pct` if used as the ceiling.
Use the theoretical peak as `peak_gflops_dp` in `roofline.json`; treat
the scalar result only as a sanity check that the benchmark ran correctly.

### 2. Select the correct memory bandwidth ceiling
Read `threads` from `performance_measurement_results.json` and
`peak_membw_1core_GBs` / `peak_membw_allcore_GBs` from
`target_environment_profile.json`:

```bash
THREADS=$(jq '.threads' performance_measurement_results.json)
if [ "$THREADS" -eq 1 ]; then
  PEAK_BW=$(jq '.peak_membw_1core_GBs' target_environment_profile.json)
  BW_LABEL="single-core"
else
  PEAK_BW=$(jq '.peak_membw_allcore_GBs' target_environment_profile.json)
  BW_LABEL="all-core (${THREADS} threads)"
fi
echo "Using ${BW_LABEL} bandwidth ceiling: ${PEAK_BW} GB/s"
```

The roofline ceiling must match the workload — comparing a single-threaded
kernel against all-core bandwidth would make the code appear artificially
close to the ceiling. Using the wrong ceiling corrupts the `efficiency_pct`
and `bound` fields and leads the hypothesis skill to wrong conclusions.

### 3. Compute arithmetic intensity of current code
If DRAM counters are available (`has_hw_counters=true`):
```bash
perf stat -e cycles,instructions,\
  uncore_imc_0/cas_count_read/,uncore_imc_0/cas_count_write/ \
  ./binary 2>&1
# bytes = (cas_read + cas_write) × 64
```
Otherwise use the analytical estimate from the loop structure.

### 4. Print ASCII roofline
```
GFLOP/s
│                                        peak compute ceiling
│                                   ┌─────────────────────── XX GFLOP/s
│                                   │ ◄─ ridge point               ● current
│                                  /       (peak / peak_BW)      (compute-bound:
│                                 /                              above ceiling line,
│                                /  ← BW-limited slope             below ceiling)
│                               /     slope = peak_BW (GB/s)
│   memory-bound region →      /
│                             /
└────────────────────────────────────────────────────────────────
        Arithmetic Intensity (AI) — FLOP per byte of memory traffic
                              ↑
                         ridge = peak_GFLOP / peak_BW
```

- **Left of ridge** (memory-bound): attainable GFLOP/s = AI × peak_BW
- **Right of ridge** (compute-bound): attainable GFLOP/s = peak_GFLOP/s
- A **memory-bound** operating point sits on the slope; a **compute-bound** point sits on the flat ceiling

### 5. Write roofline.json
Use `${ITER}` and `${TIMESTAMP}` captured in Step 0.
```json
{
  "iteration": "${ITER}",
  "timestamp": "${TIMESTAMP}",
  "threads": 1,
  "peak_gflops_dp": 48.0,
  "peak_membw_ceiling_GBs": 32.5,
  "peak_membw_ceiling_type": "single-core",
  "ridge_point_flop_per_byte": 1.48,
  "current_GFLOPS": 1.52,
  "current_AI": 85.3,
  "bound": "compute",
  "efficiency_pct": 3.2,
  "headroom_x": 31.6,
  "notes": "Far below peak; likely cause: no SIMD vectorisation"
}
```
`efficiency_pct = current_GFLOPS / attainable_GFLOPS × 100`
`headroom_x = attainable / current`

`peak_membw_ceiling_GBs` is whichever of `peak_membw_1core_GBs` or
`peak_membw_allcore_GBs` was selected in Step 2. `peak_membw_ceiling_type`
records which was used so the result is self-documenting.

Also update `peak_gflops_dp` back into `target_environment_profile.json` if
it was measured for the first time in Step 1.

---

## Notes
- Matmul at large N is almost always **compute-bound** once blocking is added.
  The efficiency gap then points to vectorisation and ILP — not cache misses.
- At small N (fits in L3), focus on L2/L3 rooflines instead of DRAM.
