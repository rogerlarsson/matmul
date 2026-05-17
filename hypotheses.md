# Hypotheses — Iteration 2
**Date:** 2026-05-18T01:22:35+02:00
**Current GFLOPS:** 73.711  (22.6% of 326 GFLOP/s multi-core compute ceiling)
**Bound:** compute  (AI=16 FLOP/byte > multi-core ridge=6.5 FLOP/byte)
**Hot function:** multiply() (73.7 GFLOP/s with 16 threads, B=64 blocking)

---

## Observation Summary

```
hot_function:          multiply
simd_in_use:           ymm (AVX2 + FMA; 46 ymm instructions)
tiling_present:        true (B=64, 6-level loops)
threads:               16 (OMP parallel for, static schedule)
GFLOP/s:               73.711 (high variance: 63–82, σ=9.3)
efficiency_pct:        22.6% of 326 GFLOP/s multi-core ceiling
bound:                 compute
inner_j_avx2_iters:    16  (BLOCK/4 = 64/4 = 16 — short, limits OOO ILP)
tile_size_kb:          96  (3×64²×8 = 96 KB << L2 1280 KB per core)
dependency_class:      independent (ii-loop per thread, no shared writes)
fp_variation_accepted: true
```

Remaining levers at this compute-bound stage:
1. **B=128** (H-RETUNE-1): doubles inner j to 32 AVX2 iters → better latency hiding;
   per-thread tile work 8× larger → lower OpenMP amortisation overhead.
2. **__restrict__** (H-RESTRICT-1): removes aliasing-check branch from inner loop;
   now compute-bound, every redundant instruction matters.
3. **OpenBLAS ceiling** (F1): establishes practical optimised-library limit.

---

## H1
**hypothesis_id:** H-RETUNE-1
**catalog_pattern:** A2 — retune_block_size
**transform_type:** retune_block_size
**expected_gain_x:** 1.8
**effort:** low
**Rationale:**
B=64 gives 16 AVX2 FMA iterations per inner j-loop. Alder Lake P-core
L2 latency ≈14 cycles; the OOO engine needs ≥14 independent loads in flight to
fully hide it — 16 iterations provides barely enough. B=128 doubles j-iterations
to 32, giving the scheduler more slack and reducing stall cycles. Tile size stays
well within L2: 3×128²×8=384 KB << 1280 KB. Per-thread work grows 8× (for the
same N), improving OpenMP thread amortisation. Theoretical AI stays at B/4=32
FLOP/byte (above ridge). Expected gain: 1.5–2× single-core, similar multi-core scaling.

**Parameters:**
  target_file: matmul.cpp
  target_symbol: BLOCK
  B_old: 64
  B_new: 128
  basis: "3×128²×8=384 KB < L2=1280 KB; inner j=32 AVX2 iters vs 16 at B=64"

**Success criterion:** GFLOPS_delta_pct >= 30 (>= 95.8 GFLOP/s multi-threaded).
**Watch for:** With N=2048 and B=128, there are only (2048/128)=16 ii-tiles for
16 threads — exactly one tile per thread (no work-stealing). If E-cores are
slower, static schedule may cause imbalance. Consider schedule(dynamic,1) if
gain is below 20%.

---

## H2
**hypothesis_id:** H-RESTRICT-1
**catalog_pattern:** B1 — add_restrict_noalias
**transform_type:** add_restrict_noalias
**expected_gain_x:** 1.08
**effort:** low
**Rationale:**
Aliasing version in inner loop emits runtime pointer check + scalar fallback path.
At 22.6% compute efficiency, frontend pressure from dead code is measurable.
Extracting raw __restrict__ pointers before the (i,k,j) inner loops eliminates
the aliasing check at loop entry.

**Parameters:**
  target_file: matmul.cpp
  target_function: multiply (inner tile loops)
  approach: |
    Before the innermost (i, k, j) loops, extract:
      const double* __restrict__ Adata = A.span().data();
      const double* __restrict__ Bdata = B.span().data();
            double* __restrict__ Cdata = C.span().data();
    Then replace A.at(i,k) with Adata[i*K+k], B.at(k,j) with Bdata[k*N+j],
    C.at(i,j) with Cdata[i*N+j].
  pointer_args: ["Adata", "Bdata", "Cdata"]

**Success criterion:** GFLOPS_delta_pct >= 5.
**Watch for:** Verify A, B, C are non-overlapping (they are — distinct Matrix objects).

---

## H3
**hypothesis_id:** H-BLAS-1
**catalog_pattern:** F1 — use_library_reference
**transform_type:** use_library_reference
**expected_gain_x:** 3.0
**effort:** medium
**Rationale:**
OpenBLAS dgemm is heavily tuned for Alder Lake (blocking, microkernel, multi-thread).
Running it at N=2048 establishes the practical ceiling — how much better an
expertly-tuned implementation can do — and determines whether further iteration
is worthwhile. This is a ceiling_reference measurement, NOT a permanent change.

**Parameters:**
  target_file: matmul.cpp
  library: openblas
  operation: dgemm
  purpose: ceiling_reference
  install: "sudo apt install libopenblas-dev"
  link_flags: "-lopenblas"

**Success criterion:** measurement only — records BLAS GFLOP/s in CHANGELOG.
**Watch for:** Revert after measuring. Do not commit OpenBLAS version as production code.
