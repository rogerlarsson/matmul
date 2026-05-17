# HPC Hypothesis Catalog

General-purpose optimization patterns for HPC-style C++ code.
Each entry defines what to look for, what to do, and the `transform_type`
tag the cpp-optimization-code-transformation skill dispatches on.

Patterns are grouped by bottleneck category. The roofline `bound` field
points to the right group: memory-bound → groups A and B first;
compute-bound → groups C and D first.

---

## A. Memory Access Patterns

### A1 — add_cache_blocking
**When to suggest:** Hot loop nest with depth ≥ 2; working set does not fit
in L1/L2; LLC miss rate > 1%; no tiling present in source.  
**What it does:** Splits loop iteration space into tiles sized to fit the
working set in a target cache level, maximising data reuse before eviction.  
**Typical gain:** 2–10×  
**Parameters to supply:**
- `loop_vars`: ordered list of loop variables (outermost first)
- `tile_sizes`: one block size per loop variable (compute from cache sizes)
- `target_cache_level`: `L1` | `L2` | `L3`
- `target_file`, `target_function`

**Trigger formula (L1 targeting, N arrays of element_size bytes):**
```
B = floor((L1d_bytes / N / element_size_bytes) ^ (1/loop_depth))
```

---

### A2 — retune_block_size
**When to suggest:** Tiling already present; L1 miss rate > 5% (B too large)
or LLC miss rate > 1% (B too small); B does not match current hardware's
cache sizes in `target_environment_profile.json`.  
**What it does:** Adjusts existing tile size constants to better match the
hardware cache hierarchy discovered during environment profiling.  
**Typical gain:** 10–50%  
**Parameters to supply:**
- `target_file`, `target_symbol` (the constant to patch)
- `B_old`, `B_new`
- `basis`: formula or cache size that justifies B_new

---

### A3 — reorder_loops
**When to suggest:** Inner loop accesses memory with non-unit stride (strided
or column-major access pattern visible in disassembly or cache sim); high L1
miss rate despite moderate working set.  
**What it does:** Permutes loop order so the innermost loop accesses memory
sequentially (unit stride). For row-major C++ arrays the fastest-varying
index should be the innermost loop variable.  
**Typical gain:** 2–5×  
**Parameters to supply:**
- `target_file`, `target_function`
- `current_order`: e.g. `["i","j","k"]`
- `new_order`: e.g. `["i","k","j"]`
- `rationale`: which array has non-unit stride and why reordering fixes it

---

### A4 — improve_data_layout
**When to suggest:** Struct-of-arrays vs array-of-structs mismatch; hot loop
accesses one field of a large struct repeatedly (strided gather pattern);
padding waste visible in `sizeof` output.  
**What it does:** Restructures data from Array-of-Structs (AoS) to
Struct-of-Arrays (SoA) so that SIMD loads fetch contiguous like-typed data
rather than interleaved fields.  
**Typical gain:** 1.5–4×  
**Parameters to supply:**
- `target_file`, `struct_name`
- `hot_fields`: list of fields accessed in the hot loop
- `layout_change`: `AoS_to_SoA` | `field_reorder` | `add_padding`

---

### A5 — add_software_prefetch
**When to suggest:** LLC miss rate > 2% with memory-bound roofline; blocked
code already in place; hardware prefetcher not effective (irregular or large
stride access).  
**What it does:** Inserts `__builtin_prefetch` hints ahead of the access
pattern so data arrives in cache before it is needed.  
**Typical gain:** 10–30%  
**Parameters to supply:**
- `target_file`, `target_function`
- `prefetch_distance`: number of iterations ahead (typically 4–16)
- `access_pattern`: `sequential` | `strided` | `indirect`

---

## B. Compiler Hints

### B1 — add_restrict_noalias
**When to suggest:** Compiler vectorisation report shows "may alias" or
"unknown dependence"; `-fopt-info-vec-missed` output mentions aliasing;
function takes pointer arguments that could overlap.  
**What it does:** Adds `__restrict__` to pointer arguments, telling the
compiler the pointers do not alias so it can vectorise and reorder freely.  
**Typical gain:** 20–80% (when aliasing was the only vectorisation blocker)  
**Parameters to supply:**
- `target_file`, `target_function`
- `pointer_args`: list of argument names to annotate

---

### B2 — enable_compiler_optimizations
**When to suggest:** Build flags do not include `-O3`, `-march=native`, or
`-ffast-math`; first iteration; compile flags in
`performance_measurement_results.json` are suboptimal.  
**What it does:** Enables full compiler optimisation, native instruction
selection, and (optionally) relaxed floating-point for additional vectorisation.  
**Note:** `-ffast-math` changes floating-point semantics — only safe if
the application does not rely on strict IEEE 754 behaviour.  
**Typical gain:** 1.5–4× over `-O2`  
**Parameters to supply:**
- `target_file`: `Makefile` | `CMakeLists.txt`
- `flags_to_add`: e.g. `["-O3", "-march=native", "-ffast-math"]`
- `ffast_math_safe`: `true` | `false`

---

## C. Vectorisation

### C1 — enable_simd
**When to suggest:** No SIMD registers (ymm/zmm) visible in disassembly of
hot loop; CPU supports AVX2 or AVX-512 per `target_environment_profile.json`.  
**What it does:** Adds SIMD flags and restructures the inner loop to be
auto-vectorisable: unit-stride innermost index, no loop-carried dependencies,
no function calls, pointer args marked `__restrict__`.  
**Typical gain:** 2–8× (proportional to SIMD width)  
**Parameters to supply:**
- `target_file`, `target_function`
- `simd_flags`: e.g. `["-mavx2", "-mfma"]` from `target_environment_profile.json`
- `blockers_to_fix`: list of vectorisation blockers from `-fopt-info-vec-missed`

---

### C2 — add_simd_intrinsics
**When to suggest:** `enable_simd` tried but compiler still failed to
auto-vectorise (confirmed by `objdump`); performance critical inner loop
with clear vectorisation structure.  
**What it does:** Replaces the inner loop with explicit AVX2/AVX-512
intrinsics, bypassing the compiler's auto-vectoriser entirely.  
**Typical gain:** up to the theoretical SIMD width (4× for AVX2 DP)  
**Parameters to supply:**
- `target_file`, `target_function`
- `simd_width`: `avx2` | `avx512`
- `element_type`: `float` | `double`
- `operation`: description of the arithmetic kernel

---

## D. Instruction Throughput

### D1 — fuse_fma
**When to suggest:** Hot loop contains separate multiply and add on the same
operands; CPU supports FMA (`fma` in `target_environment_profile.json` simd
list); IPC below theoretical peak despite vectorisation.  
**What it does:** Ensures the compiler fuses `a*b + c` into a single FMA
instruction (halves instruction count, doubles throughput for FP-heavy code).
Add `-mfma` flag; restructure loop if needed to expose the pattern.  
**Typical gain:** up to 2× for FP-bound kernels  
**⚠ Floating-point note:** FMA computes `a*b + c` with a single rounding
rather than two. This changes FP results relative to separate multiply + add.
Confirm with users that small result differences are acceptable before applying.  
**Parameters to supply:**
- `target_file`, `target_function`
- `flags_to_add`: `["-mfma"]`
- `loop_restructure_needed`: `true` | `false`
- `fp_variation_accepted`: `true` | `false` (from preparation phase)

---

### D2 — unroll_inner_loop
**When to suggest:** IPC < 50% of theoretical peak despite SIMD; loop
overhead (branch, counter update) significant relative to body; short
fixed-trip inner loop.  
**What it does:** Unrolls the inner loop by a factor of 2–8 to reduce
branch overhead and expose independent instructions for out-of-order
execution.  
**Typical gain:** 10–40%  
**Parameters to supply:**
- `target_file`, `target_function`
- `loop_var`: inner loop variable to unroll
- `unroll_factor`: 2 | 4 | 8

---

## E. Parallelism

Before suggesting any pattern in this group, verify loop independence — see
the dependency analysis checklist in the hypothesis-generation skill Step 1f.
All three patterns below also carry a **floating-point non-associativity
risk**: parallelising a reduction or reordering loop iterations can change
FP results between runs and vs the serial version. Confirm with users that
small result differences are acceptable (established in the preparation phase).

### E1a — add_openmp_embarrassingly_parallel
**Algorithm structure (from PLPP):** EmbarrassinglyParallel / Task Parallelism  
**When to suggest:** `threads = 1`; outer loop iterations are fully
independent — each iteration reads and writes only its own data, no shared
writes, no loop-carried dependencies; number of tasks >> number of cores.  
**What it does:** Adds `#pragma omp parallel for schedule(static)` to the
outermost independent loop. Static scheduling gives minimal overhead when
all iterations have roughly equal cost.  
**Typical gain:** ~N× for N cores (until memory-bound)  
**⚠ FP note:** Reordering iterations may change floating-point reduction
order if any reduction is present. Verify with `fp_variation_accepted`.  
**Parameters to supply:**
- `target_file`, `target_function`
- `loop_var`: outermost independent loop variable
- `schedule`: `static` (equal work) | `dynamic` (variable work per iteration)
- `flags_to_add`: `["-fopenmp"]`
- `fp_variation_accepted`: `true` | `false`

---

### E1b — add_openmp_reduction
**Algorithm structure (from PLPP):** Reduction  
**When to suggest:** `threads = 1`; outer loop iterations write to a shared
scalar or array accumulator (e.g. `sum += ...`, `max = max(max, ...)`); the
accumulated variable is written but not subsequently read *within* the
concurrent region.  
**What it does:** Adds `#pragma omp parallel for reduction(op:var)` so each
thread accumulates into a private copy and the runtime combines them after
the parallel region. Avoids race conditions without explicit locks.  
**Typical gain:** ~N× for N cores  
**⚠ FP note:** Reduction combination order is non-deterministic across runs.
Results will differ from the serial version and between runs. This is
mathematically valid but users must accept it.  
**Parameters to supply:**
- `target_file`, `target_function`
- `loop_var`: loop variable
- `reduction_op`: `+` | `*` | `max` | `min`
- `reduction_var`: variable being accumulated
- `flags_to_add`: `["-fopenmp"]`
- `fp_variation_accepted`: `true` | `false`

---

### E1c — add_openmp_geometric
**Algorithm structure (from PLPP):** GeometricDecomposition  
**When to suggest:** `threads = 1`; hot loop iterates over a multi-dimensional
grid or array; each iteration reads from *neighbouring* cells (halo/ghost
zone accesses) as well as its own cell; updates within one grid face or
tile are independent but boundary values are read by adjacent tiles.  
**What it does:** Decomposes the iteration space into contiguous subranges
(one per thread). Boundary cells between subranges may be read by multiple
threads (safe — reads only) but each cell is written by exactly one thread
(owner-computes). No synchronisation needed within a time step as long as
read-neighbours are from the previous step's values (common in stencil codes).  
**Typical gain:** ~N× for N cores  
**⚠ Note:** Requires verifying that neighbour reads use values from the
*previous* iteration, not the current one being written (otherwise a serial
sweep order is required and simple OpenMP won't work).  
**Parameters to supply:**
- `target_file`, `target_function`
- `loop_var`: outermost grid loop variable to parallelise
- `grid_dims`: e.g. `["i","j","k"]`
- `halo_width`: number of boundary cells shared between subranges (typically 1)
- `flags_to_add`: `["-fopenmp"]`
- `fp_variation_accepted`: `true` | `false`

---

## F. Algorithmic / Library

### F1 — use_library_reference
**When to suggest:** Final ceiling comparison; or the computation matches a
well-known operation (dense linear algebra, FFT, sparse operations) where
a vendor-optimised library exists.  
**What it does:** Replaces the hand-written kernel with a call to an
optimised library (OpenBLAS, FFTW, MKL, cuBLAS etc.). Used as a reference
ceiling measurement rather than a production change unless the library
result is acceptable.  
**Typical gain:** 2–20× over unoptimised code; establishes practical ceiling  
**Parameters to supply:**
- `target_file`, `target_function`
- `library`: `openblas` | `fftw` | `mkl` | `other`
- `operation`: e.g. `dgemm`, `fft_1d`, `sparse_mv`
- `purpose`: `ceiling_reference` | `production_replacement`

---

## Pattern selection guide

```
roofline bound = memory?
  → check A1, A2, A3, A4 first
  → then B1, B2 if not already applied

roofline bound = compute?
  → check C1 first (is SIMD enabled?)
  → then D1 (FMA), D2 (unroll)
  → then C2 if C1 failed

efficiency_pct < 10% regardless of bound?
  → check B2 first (basic flags may be missing)

threads = 1 AND bound = compute AND efficiency > 40%?
  → run dependency analysis (Step 1f in hypothesis-generation skill)
  → if fully independent iterations      → E1a (embarrassingly parallel)
  → if shared accumulator                → E1b (reduction)
  → if grid/stencil with halo reads      → E1c (geometric decomposition)
  → if loop-carried dependency found     → do NOT suggest OpenMP;
                                           address dependency first

fp_variation_accepted = false?
  → do NOT suggest D1 (fuse_fma) or any E1 variant
  → note this constraint in the hypothesis rationale

no more hypotheses or efficiency > 80%?
  → F1 (library reference) to establish ceiling
```
