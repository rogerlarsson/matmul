# Optimization CHANGELOG

**Project:** matmul
**Repository:** /home/roger/workspaceAgents/0518/matmul
**Started:** 2026-05-18T00:40:08+02:00
**Baseline description:** Serial ikj triple loop, no blocking, no SIMD, no OpenMP
**Target environment:** TBD (filled by target-environment-discovery)

---

## Summary

| Iteration | Transformation | GFLOPS before | GFLOPS after | Δ% | Outcome | Commit |
|-----------|---------------|--------------|-------------|-----|---------|--------|
| 0         | baseline              | —      | 6.256  | —     | ✅ measured  | f3e3e96 |
| 1         | add_cache_blocking              | 6.256  | 11.47  | +83%   | ✅ success | 5b52d32 |
| 2         | add_openmp_embarrassingly_parallel | 11.47 | 73.71 | +542% | ✅ success | 55fde5b |
| 3         | retune_block_size B=128            | 73.71 | 80.69 | +9.5% | ✅ success | f09b8b3 |
| 4         | add_restrict_noalias               | 80.69 | —     | —     | ❌ regression (AVX2 lost) | aa47168 (rolled back) |
| 5         | use_library_reference (OpenBLAS)   | 80.69 | 239.4 | —     | 📏 ceiling reference      | (not committed) |

---

## Iterations

### Iteration 0 — Baseline
**Date:** 2026-05-18T00:40:08+02:00
**Transformation:** none — initial measurement
**Compile flags:** -O3 -march=native -funroll-loops -ffast-math -DNDEBUG -g -fno-omit-frame-pointer
**Threads:** 1
**N:** 2048
**GFLOPS:** 6.256 (mean of 3 runs: 6.385 / 6.061 / 6.323)
**L1 miss rate:** 58.5% (perf at N=512, dominated by ijk-order verifier)
**LLC miss rate:** ~0% at N=512; high at N=2048 (96 MB >> 18 MB L3)
**Roofline efficiency:** 91.4% of attainable memory bandwidth ceiling (6.256 / 6.845 GFLOP/s)
**Bound:** Memory bandwidth (AI=0.25 FLOP/byte << ridge=2.75; headroom to compute ceiling: 12×)
**Commit:** f3e3e96
**Notes:** ikj loop order, scalar A[i][k] hoisted. At N=2048 B matrix (32 MB) is re-read from DRAM N times → ~0.25 FLOP/byte arithmetic intensity → DRAM-bound.

## Iteration 3 — 2026-05-18T01:22:35+02:00
**hypothesis_id:** H-RETUNE-1
**catalog_pattern:** A2 — retune_block_size
**transform_type:** retune_block_size
**GFLOPS before:** 73.711
**GFLOPS after:** 80.694  (+9.5%)
**Outcome:** success (below 30% target; positive but modest)
**Commit:** f09b8b3
**Notes:** BLOCK 64→128. Tile 96→384 KB (still fits L2). Inner j-loop doubled from 16→32 AVX2 iterations. Gain +9.5% vs expected +30%. High variance (σ=9.1, range 70–88 GFLOP/s) — laptop turbo boost makes precise measurement difficult. With N=2048 and B=128, exactly 16 ii-tiles for 16 threads (1 per thread), so load imbalance between P-cores and E-cores may limit gain. Next: H-RESTRICT-1 or H-BLAS-1 ceiling reference.

#### Build command
```
g++ -std=c++20 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion \
    -Wnull-dereference -Wdouble-promotion \
    -O3 -march=native -funroll-loops -ffast-math -DNDEBUG \
    -fopenmp \
    matmul.cpp -o matmul
```

## Iteration 2 — 2026-05-18T01:08:20+02:00
**hypothesis_id:** H-OMP-1
**catalog_pattern:** E1a — add_openmp_embarrassingly_parallel
**transform_type:** add_openmp_embarrassingly_parallel
**GFLOPS before:** 11.471
**GFLOPS after:** 73.711  (+542%)
**Outcome:** success
**Commit:** 55fde5b
**Notes:** `#pragma omp parallel for schedule(static)` on outer ii-loop. All 16 threads active. Run-to-run variance 13% (63–82 GFLOP/s) — turbo boost fluctuation on laptop under thermal load. Mean 73.7 GFLOP/s at N=2048. Total cumulative gain: 73.7 / 6.256 = 11.8× over baseline. Now compute-bound at ~25% of multi-core compute ceiling. Next: retune BLOCK to 128 to improve per-core latency hiding, and/or use_library_reference to establish BLAS ceiling.

## Iteration 1 — 2026-05-18T01:00:23+02:00
**hypothesis_id:** H-BLOCK-1
**catalog_pattern:** A1 — add_cache_blocking
**transform_type:** add_cache_blocking
**GFLOPS before:** 6.256
**GFLOPS after:** 11.47  (+83%)
**Outcome:** success (below expected 200%, but not regression)
**Commit:** 5b52d32
**Notes:** 64×64×64 tile blocking, loop order (ii,kk,jj,i,k,j). AVX2+FMA vectorization preserved (vfmadd213pd, 46 ymm instructions). Success criterion (≥200%) not met — gain is 83%. Root cause: with B=64, the inner j-loop has only 16 AVX2 iterations, insufficient to hide L2 read latency (~14 cycles). Code is now compute-bound at ~15% of peak (not memory-bound — throughput is similar at N=512 and N=2048). Next: retune block size to B=128 (more independent FMAs per tile) or add OpenMP to scale across 12 cores.

## Iteration 5 — 2026-05-18T01:45:00+02:00
**hypothesis_id:** H-BLAS-1
**catalog_pattern:** F1 — use_library_reference
**transform_type:** use_library_reference
**GFLOPS before:** 80.694
**GFLOPS after:** 239.4 (mean of 245.9 / 244.8 / 227.4)
**Outcome:** ceiling reference (not a permanent change — benchmark only)
**Commit:** (not committed — blas_bench.cpp removed after measurement)
**Notes:** OpenBLAS 0.3.26 cblas_dgemm at N=2048, CblasRowMajor. 239 GFLOP/s = 73.3% of 326 GFLOP/s theoretical multi-core ceiling. Our best (80.7 GFLOP/s) is 33.7% of OpenBLAS. Gap of ~3× to library. Closing this gap requires an AVX2 microkernel with register tiling (6×16 or 8×12 double accumulator tile), explicit prefetch, and careful scheduling — the same techniques OpenBLAS uses internally. Cumulative gain vs baseline: 80.7 / 6.256 = 12.9×.

## Iteration 4 — 2026-05-18T01:37:53+02:00
**hypothesis_id:** H-RESTRICT-1
**catalog_pattern:** B1 — add_restrict_noalias
**transform_type:** add_restrict_noalias
**GFLOPS before:** 80.694
**GFLOPS after:** —  (rolled back)
**Outcome:** regression — AVX2 vectorization lost
**Commit:** aa47168 (rolled back — change discarded, not committed)
**Notes:** Replaced A.at()/B.at()/C.at() calls with raw __restrict__ pointer indexing (Adata[i*K+k] etc). Compiler reported "not vectorized: complicated access pattern" on inner j-loop (line 121). objdump showed 0 ymm instructions vs 251 before. Reverted with `git checkout -- matmul.cpp`. Root cause: the indirect index expressions (i*N+j with variable N) may have confused the vectorizer's dependence analysis even with __restrict__. The A.at() inline path vectorized cleanly; the explicit pointer form did not. Discard H-RESTRICT-1 entirely.

<!-- subsequent iterations appended here by cpp-optimization-code-transformation
     using the template below — do not edit this comment

## Iteration ${ITER} — ${TIMESTAMP}
**hypothesis_id:** 
**catalog_pattern:** 
**transform_type:** 
**GFLOPS before:** 
**GFLOPS after:**   (+X%)
**Outcome:** success | regression | correctness-failure | reverted
**Commit:** ${COMMIT}  (or ${PRE_COMMIT} (rolled back) on regression/failure)
**Notes:** 

-->
