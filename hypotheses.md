# Hypotheses — Iteration 0
**Date:** 2026-05-18T00:54:26+02:00
**Current GFLOPS:** 6.256  (91.4% of memory bandwidth ceiling; 8.3% of peak compute)
**Bound:** memory  (AI = 0.25 FLOP/byte << ridge = 2.75 FLOP/byte)
**Hot function:** multiply() (6% of samples at N=512; dominates at N=2048 in wall time)

---

## Observation Summary

```
hot_function:          multiply (target); verify_brute dominates perf samples at N=512
simd_in_use:           ymm  (AVX2 vfmadd213pd, vbroadcastsd, vmovupd — inner j-loop vectorized 4×)
inner_loop_stride:     unit (B[k][j] row-sequential, C[i][j] row-sequential)
vectorisation_blocker: aliasing version present (runtime check; ymm path taken for std::vector data)
unroll_present:        yes (ymm2..ymm13 visible — ≥8 ymm FMAs per inner-j iteration)
IPC:                   0.35 (perf sample; dominated by verify_brute's ijk cache thrashing)
L1_miss_rate:          58.5% (dominated by verify; multiply's ikj is sequential)
LLC_miss_rate:         ~100% at N=2048 (3×2048²×8=96 MB >> 18 MB L3)
tiling_present:        false
threads:               1
compile_flags_ok:      true (-O3 -march=native -funroll-loops -ffast-math -DNDEBUG)
fp_variation_accepted: true (ikj accumulation order unchanged within any single thread)
dependency_class:      independent  (multiply i-loop: each i writes only C[i,:])
reduction_var:         null
```

The inner j-loop is already AVX2+FMA vectorized and unrolled by the compiler.
The **sole bottleneck** is that B (32 MB at N=2048) is re-read from DRAM for every row
of A — N=2048 times — giving AI=0.25 FLOP/byte. We are at 91% of the single-core
DRAM ceiling with no compute headroom left in the current access pattern.

Nothing in groups C or D will help: SIMD is already active and FMA is in use.
Groups A (cache blocking) and E (parallelism) are the levers.

---

## H1
**hypothesis_id:** H-BLOCK-1
**catalog_pattern:** A1 — add_cache_blocking
**transform_type:** add_cache_blocking
**expected_gain_x:** 5.0
**effort:** medium
**Rationale:**
No tiling present. At N=2048, A+B+C = 96 MB >> 18 MB L3; B matrix is re-read
from DRAM N=2048 times giving AI=0.25 FLOP/byte. Blocking with B=64 produces L2-fitting
tiles (3×64²×8=96 KB << L2=1280 KB) and estimated AI≈5.3 FLOP/byte, which is
well above the ridge point (2.75 FLOP/byte). The code becomes compute-bound;
attainable GFLOP/s rises from 6.85 → ~75 GFLOP/s ceiling with real efficiency
of 30–50 GFLOP/s expected (5–8× gain). This is the foundational transformation —
all other gains multiply on top of it.

**Parameters:**
  target_file: matmul.cpp
  target_function: multiply
  loop_vars: ["i", "k", "j"]
  current_order: ikj (no blocking)
  tile_sizes: {i: 64, k: 64, j: 64}
  target_cache_level: L2
  tile_basis: "3 × 64² × 8 = 96 KB fits L2 (1280 KB); AI = 64/12 ≈ 5.3 FLOP/byte > ridge 2.75"
  element_type: double
  simd_alignment: 4 doubles = 32 bytes (tile size already multiple of 4)
  new_loop_structure: |
    for ii in 0..M step 64:
      for kk in 0..K step 64:
        for jj in 0..N step 64:
          for i in ii..min(ii+64,M):
            for k in kk..min(kk+64,K):
              a_ik = A.at(i,k)
              for j in jj..min(jj+64,N):
                C.at(i,j) += a_ik * B.at(k,j)

**Success criterion:** GFLOPS_delta_pct >= 200 (i.e. at least 3× = 18.8 GFLOP/s);
ymm registers still visible in objdump of inner j-loop.
**Watch for:** If gain < 3×, tile sizes may need retuning (A2). Also check that
the compiler still vectorises the innermost j-loop after restructuring.

---

## H2
**hypothesis_id:** H-OMP-1
**catalog_pattern:** E1a — add_openmp_embarrassingly_parallel
**transform_type:** add_openmp_embarrassingly_parallel
**expected_gain_x:** 1.8
**effort:** low
**Rationale:**
multiply's outer i-loop is embarrassingly parallel: iteration i reads A[i,:] (read-only
span of A row) and all of B (read-only), and writes only C[i,:]. No shared writes,
no loop-carried dependencies, no reduction variable. Parallelising the i-loop with
OpenMP pushes memory bandwidth usage from single-core (27.38 GB/s) to all-core
(50.45 GB/s ceiling), lifting attainable GFLOP/s from 6.85 → 12.6 GFLOP/s
(still memory-bound without blocking). OpenMP alone is a ~1.8× gain. Combined with
H1 (blocking), OpenMP can scale near-linearly to 12 cores on the compute-bound
problem — potentially 30–60× over baseline.

**Parameters:**
  target_file: matmul.cpp
  target_function: multiply
  loop_var: i  (outermost loop in multiply)
  pragma: "#pragma omp parallel for schedule(static)"
  flags_to_add: ["-fopenmp"]
  makefile_ldflags_to_add: "-fopenmp"
  fp_variation_accepted: true  (i-loop parallelism does not reorder k-accumulation)
  schedule: static  (all i-iterations cost O(K×N) = equal work for square matrices)

**Success criterion:** GFLOPS_delta_pct >= 50 (> 9.4 GFLOP/s); perf shows 
multiple threads active via `perf stat -e task-clock`.
**Watch for:** Without blocking, bandwidth saturation limits gain to ~1.8×.
Apply H1 first for maximum benefit. Also ensure the Makefile links with -fopenmp.

---

## H3
**hypothesis_id:** H-RESTRICT-1
**catalog_pattern:** B1 — add_restrict_noalias
**transform_type:** add_restrict_noalias
**expected_gain_x:** 1.08
**effort:** low
**Rationale:**
The compiler emits a runtime aliasing check inside multiply ("loop versioned for
vectorization because of possible aliasing" in -fopt-info-vec-missed). This means
two code paths exist: the fast ymm path and a scalar fallback, plus a pointer
comparison at loop entry. While the ymm path is always taken for std::vector data,
adding __restrict__ to the raw pointer variables used inside the inner loop eliminates
the branch and the scalar dead path, slightly reducing code size and branch
misprediction risk. Gain will be small (~5–10%) since we are memory-bound, not
instruction-bound. Useful to apply once blocking makes us compute-bound.

**Parameters:**
  target_file: matmul.cpp
  target_function: multiply
  approach: extract raw pointers from matrix data vectors before inner loops and
            annotate with __restrict__; e.g.
            const double* __restrict__ bptr = B.span().data() + k * N;
                  double* __restrict__ cptr = C.span().data() + i * N;
  pointer_args: ["bptr (B row k)", "cptr (C row i)"]

**Success criterion:** GFLOPS_delta_pct >= 5; aliasing-version branch no longer
appears in objdump (no parallel scalar fallback loop).
**Watch for:** Must verify aliasing never actually occurs (A, B, C are distinct
Matrix objects — they don't alias). Apply after blocking for meaningful measurement.
