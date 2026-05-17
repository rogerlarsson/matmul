# Hypotheses — Iteration 1
**Date:** 2026-05-18T01:08:20+02:00
**Current GFLOPS:** 11.471  (15.3% of 75.2 GFLOP/s compute ceiling)
**Bound:** compute  (AI ≈ 16 FLOP/byte >> ridge 2.75; similar throughput at N=512 and N=2048)
**Hot function:** multiply() (compute-bound; verifier still dominates perf samples at N=512)

---

## Observation Summary

```
hot_function:          multiply (target)
simd_in_use:           ymm  (AVX2 vfmadd213pd preserved, 46 ymm instructions; vbroadcastsd + vmovupd)
inner_loop_stride:     unit (j-loop: B[k][jj..jj+BLOCK] and C[i][jj..jj+BLOCK] sequential)
vectorisation_blocker: aliasing version still present (runtime check; ymm path always taken)
tiling_present:        true  (64×64×64 BLOCK)
IPC:                   0.39  (verifier-dominated; real multiply IPC likely ~0.5-0.8)
L1_miss_rate:          61.2% (verifier-dominated)
LLC_miss_rate:         0.53% (N=512; data fits in L3 → blocking effective at small N)
threads:               1
compile_flags_ok:      true (-O3 -march=native -funroll-loops -ffast-math -DNDEBUG)
fp_variation_accepted: true (i-loop parallelism doesn't reorder k-accumulation per thread)
dependency_class:      independent  (multiply outer ii/i-loops; each i writes only C[i,:])
reduction_var:         null
```

The code is now compute-bound. The 15.3% compute efficiency gap has two components:
1. **L2 latency not hidden**: inner j-loop has BLOCK/4 = 16 AVX2 FMA iterations per (i,k) pair.
   With L2 latency ~14 cycles and only ~2 independent FMA chains visible to the OOO engine,
   the CPU stalls waiting for B[k][jj:] loads.
2. **Single-threaded**: 11 idle cores.

C and D group checks:
- C1 (SIMD): already active → skip
- D1 (FMA): already active (vfmadd213pd) → skip
- D2 (unroll): already unrolled by compiler (8+ ymm regs) → marginal gain expected
- C2 (intrinsics): compiler already vectorizes; intrinsics only needed if auto-vec failed

Effective levers: **E1a (OpenMP)** — scale to all cores; **A2 (retune block size)** — B=128
hides latency better by doubling inner-loop length.

---

## H1
**hypothesis_id:** H-OMP-1
**catalog_pattern:** E1a — add_openmp_embarrassingly_parallel
**transform_type:** add_openmp_embarrassingly_parallel
**expected_gain_x:** 8.0
**effort:** low
**Rationale:**
multiply's outer ii-loop is embarrassingly parallel: each ii-block works on C[ii:ii+64, :]
(private write range), reads A[ii:ii+64, :] (private rows), and reads all of B (shared
read-only). No shared writes. Adding `#pragma omp parallel for schedule(static)` to the
outer ii-loop distributes work across 12 cores. Each core has a private L2 (1.28 MB)
sufficient to hold 3 tiles (96 KB). B tiles will be shared from L3 or DRAM — with 12
cores, effective bandwidth rises to all-core (50.45 GB/s). Since we are compute-bound
(AI=16 >> ridge), the speedup is compute-limited: 12 cores × 11.5 GFLOP/s = ~138 GFLOP/s
theoretical; real world 50–80 GFLOP/s expected (contention, OS jitter, memory sharing).
fp_variation_accepted: true — i-loop parallelism doesn't change k-accumulation order within any thread.

**Parameters:**
  target_file: matmul.cpp
  target_function: multiply
  loop_var: ii  (outermost loop — the tile-level i-loop)
  pragma: "#pragma omp parallel for schedule(static)"
  placement: immediately before `for (std::size_t ii = 0; ii < M; ii += BLOCK)`
  flags_to_add: ["-fopenmp"]
  makefile_ldflags_to_add: "-fopenmp"
  schedule: static  (all ii-tiles cost O(K×N) = equal work for square matrices)
  fp_variation_accepted: true

**Success criterion:** GFLOPS_delta_pct >= 300 (>= 45.9 GFLOP/s at N=2048);
`perf stat` shows >1 thread active.
**Watch for:** If gain < 4×, cores may be contending for shared L3/DRAM bandwidth on B.
In that case, apply H-RETUNE-1 next to reduce B traffic per core.

---

## H2
**hypothesis_id:** H-RETUNE-1
**catalog_pattern:** A2 — retune_block_size
**transform_type:** retune_block_size
**expected_gain_x:** 1.8
**effort:** low
**Rationale:**
Current BLOCK=64 gives 16 AVX2 FMA iterations per inner j-loop — insufficient to hide
L2 read latency (~14 cycles on Alder Lake). Increasing to BLOCK=128 doubles the j-loop
length to 32 AVX2 iterations, giving the out-of-order engine more independent loads in
flight and better amortizing the latency cost. Tile size: 3×128²×8=384 KB << L2 (1280 KB) ✓.
AI: 128/4 = 32 FLOP/byte (still strongly compute-bound). Expected single-core gain: 1.5–2×
(from ~11.5 to 17–23 GFLOP/s), which then multiplies with H-OMP-1 for maximum combined effect.

**Parameters:**
  target_file: matmul.cpp
  target_symbol: BLOCK
  B_old: 64
  B_new: 128
  basis: "3 × 128² × 8 = 384 KB fits L2 (1280 KB); doubles inner j-loop from 16 to 32 AVX2 iters"

**Success criterion:** GFLOPS_delta_pct >= 30 (>= 14.9 GFLOP/s single-threaded).
**Watch for:** If gain < 20%, try B=96 or B=256 — optimal B depends on Alder Lake's
OOO window size and L2 associativity.

---

## H3
**hypothesis_id:** H-RESTRICT-1
**catalog_pattern:** B1 — add_restrict_noalias
**transform_type:** add_restrict_noalias
**expected_gain_x:** 1.08
**effort:** low
**Rationale:**
Aliasing version still present (compiler emits runtime check + scalar fallback path).
Now that we are compute-bound, eliminating the dead scalar code path and branch
reduces frontend pressure. Expected gain: 5–10% (small but free). Best applied
after OMP and retune to measure cleanly.

**Parameters:**
  target_file: matmul.cpp
  target_function: multiply (inner tile loops)
  approach: extract raw double* pointers before inner (i,k,j) loops with __restrict__;
            e.g. const double* __restrict__ arow = A.span().data() + i * K + kk;
                 const double* __restrict__ brow = B.span().data() + k * N + jj;
                       double* __restrict__ crow = C.span().data() + i * N + jj;
  pointer_args: ["arow (A row slice)", "brow (B row slice)", "crow (C row slice)"]

**Success criterion:** GFLOPS_delta_pct >= 5; aliasing branch removed from objdump.
**Watch for:** Verify A, B, C are non-overlapping Matrix objects before applying.
