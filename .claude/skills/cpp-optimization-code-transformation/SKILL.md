---
name: cpp-optimization-code-transformation
description: >
  Applies a single C++ code transformation specified by decision.json from
  cpp-optimization-decision-point. Reads the transform_type field and dispatches
  to the matching parameter-driven pattern. All code-specific details (file names,
  function names, symbols, sizes) come from decision.json parameters — the skill
  makes no assumptions about the project structure. If action is stop, records
  the final CHANGELOG entry and exits. Rebuilds, verifies correctness, runs a
  quick timing check, commits to git, appends the outcome to CHANGELOG.md, and
  increments iteration.txt so the next pass through the loop uses the correct number.
compatibility: Requires bash, gcc/g++ with AVX2 support, make, git, jq, taskset (util-linux).
metadata:
  ooda-phase: act
  version: "1.1"
allowed-tools: Bash Read Write Edit
---

# Code Transformation

Run **every iteration**, after cpp-optimization-decision-point.

## Inputs
- `iteration.txt` — current iteration number (read at Step 1; incremented at Step 7)
- `decision.json` (sole source of what to change and where)
- `target_environment_profile.json` (cache sizes, SIMD flags)
- `performance_measurement_results.json` (baseline GFLOPS)

---

## Step 1 — Check action and read iteration counter

```bash
ACTION=$(jq -r '.action' decision.json)
ITER=$(cat iteration.txt 2>/dev/null || echo 0)
TIMESTAMP=$(date -Iseconds)
echo "Action: ${ACTION}  |  Iteration: ${ITER}  |  Timestamp: ${TIMESTAMP}"
```

Read `ITER` from `iteration.txt`, not from `decision.json`. The `iteration`
field in `decision.json` is informational; `iteration.txt` is the authoritative
counter. If the two disagree, trust `iteration.txt` and log the mismatch.

- `"stop"` → skip to Step 6 (final CHANGELOG entry), then exit the loop
- `"transform"` → continue to Step 2

---

## Step 2 — Pre-transformation git checkpoint

```bash
HYP=$(jq -r '.hypothesis_id' decision.json)
git add -A && git commit -m "pre-iter-${ITER}: before ${HYP}"
PRE_COMMIT=$(git rev-parse --short HEAD)
echo "Pre-commit checkpoint: ${PRE_COMMIT}"
```

Clean rollback point before any changes. `${PRE_COMMIT}` is the hash to
pass to `git reset` if a rollback is needed later in this iteration.

---

## Step 3 — Dispatch on transform_type

```bash
TRANSFORM=$(jq -r '.transform_type' decision.json)
FILE=$(jq -r '.parameters.target_file' decision.json)
FN=$(jq -r '.parameters.target_function // ""' decision.json)
```

All parameter values come from `decision.json`. Do not read `hypotheses.md`.

---

### enable_compiler_optimizations

```bash
FLAGS=$(jq -r '.parameters.flags_to_add[]' decision.json | tr '\n' ' ')
FAST_MATH=$(jq -r '.parameters.ffast_math_safe' decision.json)
```

Add flags to the build system file (`$FILE` is Makefile or CMakeLists.txt):
```bash
# Makefile:
echo "CXXFLAGS += ${FLAGS}" >> $FILE
# CMakeLists.txt:
# add_compile_options(${FLAGS}) in the appropriate target
```

If `ffast_math_safe` is `false`, omit `-ffast-math` even if it appears in
`flags_to_add` — log the omission in the CHANGELOG watch_for field.

---

### add_restrict_noalias

```bash
ARGS=$(jq -r '.parameters.pointer_args[]' decision.json)
```

Add `__restrict__` to each listed pointer argument in the function signature:
```cpp
// Before: void compute_kernel(double* A, double* B, double* C, int N)
// After:  void compute_kernel(double* __restrict__ A,
//                             double* __restrict__ B,
//                             double* __restrict__ C, int N)
```

Verify the change with `grep __restrict__ $FILE`.
**Correctness note:** if the pointers actually alias at runtime this is
undefined behaviour — run the correctness check carefully.

---

### enable_simd

```bash
FLAGS=$(jq -r '.parameters.simd_flags[]' decision.json | tr '\n' ' ')
BLOCKERS=$(jq -r '.parameters.blockers_to_fix[]' decision.json)
```

1. Add flags to build system: `CXXFLAGS += ${FLAGS}`
2. Apply each blocker fix listed in `blockers_to_fix` (e.g. add `__restrict__`,
   move function call out of loop, change innermost index to unit stride)
3. After building, verify vectorisation succeeded:
```bash
objdump -d ./binary | grep -c "ymm\|zmm"
# Must be > 0 in the hot function; if 0 check -fopt-info-vec-missed output
```

---

### add_simd_intrinsics

```bash
WIDTH=$(jq -r '.parameters.simd_width' decision.json)    # avx2 | avx512
ETYPE=$(jq -r '.parameters.element_type' decision.json)  # float | double
```

Replace the inner loop body with intrinsics. AVX2 double-precision template:
```cpp
#include <immintrin.h>
// Process 4 doubles per iteration:
// _mm256_loadu_pd   — unaligned load  (use _mm256_load_pd if 32B aligned)
// _mm256_fmadd_pd   — fused multiply-add: a*b + c
// _mm256_storeu_pd  — unaligned store
// Ensure loop trip count is a multiple of the vector width, or add scalar tail
```

Only apply if `enable_simd` was already tried and confirmed not to
auto-vectorise (check CHANGELOG.md).

---

### add_cache_blocking

```bash
VARS=$(jq -r '.parameters.loop_vars[]' decision.json)
TILES=$(jq -r '.parameters.tile_sizes | to_entries[] | "\(.key)=\(.value)"' decision.json)
LEVEL=$(jq -r '.parameters.target_cache_level' decision.json)
```

If `tile_sizes` is not supplied, compute from `target_environment_profile.json`:
```bash
L1=$(jq '.cache.L1d_KB' target_environment_profile.json)
DEPTH=$(echo "$VARS" | wc -w)
N_ARRAYS=$(jq '.parameters.num_arrays // 3' decision.json)
ELEM=$(jq '.parameters.element_size_bytes // 8' decision.json)
B=$(python3 -c "import math; print(int(math.floor(($L1*1024/$N_ARRAYS/$ELEM)**(1/$DEPTH))))")
```

Wrap the existing loop nest with tile loops. Loop order inside the tile
block should place the unit-stride index innermost.

---

### retune_block_size

```bash
SYMBOL=$(jq -r '.parameters.target_symbol' decision.json)
B_NEW=$(jq -r '.parameters.B_new' decision.json)
```

```bash
sed -i "s/\(${SYMBOL}\s*[=:]\s*\)[0-9]\+/\1${B_NEW}/" $FILE
grep "${SYMBOL}" $FILE   # verify substitution before building
```

---

### reorder_loops

```bash
CURRENT=$(jq -r '.parameters.current_order | join(",")' decision.json)
NEW=$(jq -r '.parameters.new_order | join(",")' decision.json)
```

Permute the loop variables so the innermost index gives unit-stride memory
access. The rationale in `decision.json` identifies which array had
non-unit stride and why the new order fixes it. Apply the change manually
in `$FILE` at function `$FN`.

---

### improve_data_layout

```bash
CHANGE=$(jq -r '.parameters.layout_change' decision.json)
STRUCT=$(jq -r '.parameters.struct_name' decision.json)
HOT=$(jq -r '.parameters.hot_fields[]' decision.json)
```

- `AoS_to_SoA`: split `struct { T x; T y; T z; }[]` into
  `T x[]; T y[]; T z[];` — hot fields listed in `hot_fields` are accessed
  sequentially after the change
- `field_reorder`: move `hot_fields` to the start of the struct to reduce
  cache line waste
- `add_padding`: add alignment padding so hot fields begin on a cache line
  boundary

---

### add_software_prefetch

```bash
DIST=$(jq -r '.parameters.prefetch_distance' decision.json)
```

```cpp
// Insert ahead of the access in the loop body:
__builtin_prefetch(&array[i + DIST], 0, 1);
// args: (address, rw: 0=read 1=write, locality: 0=none 3=L1)
```

Tune `prefetch_distance` by measuring: too small → no benefit; too large →
cache pollution. Start with value from `decision.json` parameters.

---

### fuse_fma

```bash
FLAGS=$(jq -r '.parameters.flags_to_add[]' decision.json | tr '\n' ' ')
RESTRUCTURE=$(jq -r '.parameters.loop_restructure_needed' decision.json)
FP_OK=$(jq -r '.parameters.fp_variation_accepted' decision.json)
```

If `fp_variation_accepted` is `false` — stop, do not apply. FMA uses a
single rounding instead of two, which changes FP results vs separate
multiply + add.

1. Add `-mfma` to build flags
2. If `loop_restructure_needed` is `true`: ensure the multiply and add
   operate on the same operands in sequence so the compiler can fuse them:
   `result += a[i] * b[i]` → fuses to `vfmadd`

Verify fusion: `objdump -d ./binary | grep -c "vfmadd\|vfnmadd"`

---

### unroll_inner_loop

```bash
FACTOR=$(jq -r '.parameters.unroll_factor' decision.json)
LOOPVAR=$(jq -r '.parameters.loop_var' decision.json)
```

```cpp
// Substitute the actual unroll_factor value from decision.json as a literal —
// GCC requires an integer constant, not a variable or macro:
#pragma GCC unroll 4   // ← replace 4 with the value from parameters.unroll_factor
```

Or use `-funroll-loops` in compile flags for automatic unrolling.
Check that the trip count is a multiple of the unroll factor, or add
bounds handling.

---

### add_openmp_embarrassingly_parallel

```bash
LOOPVAR=$(jq -r '.parameters.loop_var' decision.json)
SCHED=$(jq -r '.parameters.schedule' decision.json)
FP_OK=$(jq -r '.parameters.fp_variation_accepted' decision.json)
FLAGS=$(jq -r '.parameters.flags_to_add[]' decision.json | tr '\n' ' ')
```

If `fp_variation_accepted` is `false` — stop, do not apply, record as
blocked in CHANGELOG.md and return to cpp-optimization-hypothesis-generation.

1. Add `-fopenmp` to build flags
2. Add pragma before the outermost independent loop:
```cpp
#pragma omp parallel for schedule(SCHED)
for (...LOOPVAR...) { ... }
```
3. After applying, update `threads` to `$(nproc)` in the next
   performance measurement so the roofline skill selects `peak_membw_allcore_GBs`.

---

### add_openmp_reduction

```bash
LOOPVAR=$(jq -r '.parameters.loop_var' decision.json)
OP=$(jq -r '.parameters.reduction_op' decision.json)
VAR=$(jq -r '.parameters.reduction_var' decision.json)
FP_OK=$(jq -r '.parameters.fp_variation_accepted' decision.json)
FLAGS=$(jq -r '.parameters.flags_to_add[]' decision.json | tr '\n' ' ')
```

If `fp_variation_accepted` is `false` — stop, do not apply.

```cpp
#pragma omp parallel for reduction(OP:VAR)
for (...LOOPVAR...) { ... }
```

The `reduction` clause gives each thread a private copy of `VAR`
initialised to the identity element (0 for `+`, 1 for `*`), then combines
them after the parallel region. No locks needed.

---

### add_openmp_geometric

```bash
LOOPVAR=$(jq -r '.parameters.loop_var' decision.json)
HALO=$(jq -r '.parameters.halo_width' decision.json)
FP_OK=$(jq -r '.parameters.fp_variation_accepted' decision.json)
FLAGS=$(jq -r '.parameters.flags_to_add[]' decision.json | tr '\n' ' ')
```

If `fp_variation_accepted` is `false` — stop, do not apply.

```cpp
// Owner-computes: each thread writes only its own subrange
#pragma omp parallel for schedule(static)
for (...LOOPVAR...) {
    // reads from neighbours are safe if using previous-step values
    // writes are to this thread's own cells only
}
```

Verify before building: check that the neighbour reads in the loop body
use values from the *previous* time step (or a separate read buffer), not
the same array being written. If the same array is both read and written
within one sweep, simple OpenMP is not safe — flag this in CHANGELOG.md.

---

### use_library_reference

```bash
LIB=$(jq -r '.parameters.library' decision.json)
OP=$(jq -r '.parameters.operation' decision.json)
PURPOSE=$(jq -r '.parameters.purpose' decision.json)
```

Install the library if needed:
- `openblas`: Ubuntu `sudo apt install libopenblas-dev` / Rocky `sudo dnf install openblas-devel`
- `fftw`: Ubuntu `sudo apt install libfftw3-dev` / Rocky `sudo dnf install fftw-devel`
- `mkl`: install via Intel oneAPI toolkit

Replace the hot function with the library call. If `purpose` is
`ceiling_reference`, record the result in CHANGELOG.md and revert
afterwards — this is a measurement, not a permanent change.

---

## Step 4 — Build and correctness check

```bash
make clean && make -j$(nproc)
# Run the project's own correctness check — adapt as needed:
./binary --verify 2>&1 | tail -5
```

If correctness fails:
```bash
git reset --hard ${PRE_COMMIT}
```
Record `"correctness-failure"` as outcome in CHANGELOG.md and return to
cpp-optimization-hypothesis-generation. Do not commit.

---

## Step 5 — Quick timing check

```bash
taskset -c 0 /usr/bin/time -v ./binary 2>&1 | grep "Elapsed"
```

Compare against `GFLOPS` in `performance_measurement_results.json`.
If slower (regression):
```bash
git reset --hard ${PRE_COMMIT}
```
Record `"regression"` as outcome in CHANGELOG.md.

---

## Step 6 — Update CHANGELOG.md

Append to the summary table and add a full iteration block.
Use `${ITER}`, `${TIMESTAMP}`, and `${COMMIT}` captured in Steps 1 and 7.
Write Step 6 *after* Step 7 so `${COMMIT}` is available.

```markdown
## Iteration ${ITER} — ${TIMESTAMP}
**hypothesis_id:** H-SIMD-1
**catalog_pattern:** C1 — enable_simd
**transform_type:** enable_simd
**GFLOPS before:** 6.2
**GFLOPS after:** 22.1  (+257%)
**Outcome:** success | regression | correctness-failure | reverted
**Commit:** ${COMMIT}
**Notes:** <watch_for from decision.json, plus observations>
```

For regression or correctness-failure, set `**Commit:** ${PRE_COMMIT} (rolled back)`.

---

## Step 7 — Commit and increment iteration counter

```bash
MSG=$(jq -r '.git_commit_message' decision.json)
git add -A && git commit -m "${MSG}"
COMMIT=$(git rev-parse --short HEAD)
echo "Committed: ${COMMIT}"
```

After a successful commit, increment `iteration.txt` so the next pass
through the loop reads the correct number:

```bash
echo $((ITER + 1)) > iteration.txt
```

Then write the CHANGELOG entry (Step 6) using `${COMMIT}`.

**Do not increment on regression or correctness-failure** — the iteration
number should reflect completed iterations with committed changes, not
attempted ones. On rollback, `iteration.txt` stays at `${ITER}` and the
next pass re-uses that number.

Return to cpp-optimization-performance-measurement for the next iteration,
or exit if `action` was `"stop"`.

---

## Notes
- All file and function names come from `decision.json` — never hardcode
  project-specific paths or symbols in this skill.
- For `retune_block_size` and `add_restrict_noalias`, always verify the
  `sed` substitution with `grep` before building.
- After `add_openmp`, the next roofline run automatically picks up the
  correct all-core bandwidth ceiling via the `threads` field.
- `use_library_reference` with `purpose: ceiling_reference` should be
  reverted after measuring — it establishes a bound, not a deliverable.
