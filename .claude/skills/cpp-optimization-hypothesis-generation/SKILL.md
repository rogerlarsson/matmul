---
name: cpp-optimization-hypothesis-generation
description: >
  Observes the hot loop structure of the current code (disassembly, compiler
  vectorisation report, cache miss rates, perf IPC), then matches those
  observations against the general HPC pattern catalog in
  references/hypothesis-catalog.md to produce a ranked list of concrete,
  testable hypotheses. Each hypothesis includes a structured transform_type
  and fully specified parameters so the act skill can apply it without further
  interpretation. Use every OODA iteration after cpp-optimization-roofline,
  before cpp-optimization-decision-point. Writes hypotheses.md.
compatibility: Requires bash, objdump (binutils), perf or valgrind, gcc with -fopt-info-vec-missed.
metadata:
  ooda-phase: orient
  version: "1.1"
allowed-tools: Bash Read Write
---

# Hypothesis Generation

Run **every iteration**, after cpp-optimization-roofline. Writes `hypotheses.md`.
Read `references/hypothesis-catalog.md` before starting — it defines the full
pattern vocabulary and trigger conditions.

## Inputs
- `iteration.txt` — current iteration number (read at Step 0)
- `target_environment_profile.json`, `performance_measurement_results.json`,
  `roofline.json`
- `CHANGELOG.md` (history of tried transformations)
- Source files and compiled binary of current implementation

---

## Step 0 — Read iteration counter and capture timestamp
```bash
ITER=$(cat iteration.txt 2>/dev/null || echo 0)
TIMESTAMP=$(date -Iseconds)
echo "Iteration: ${ITER}  |  Timestamp: ${TIMESTAMP}"
```
Use `${ITER}` in the `# Hypotheses — Iteration N` header of `hypotheses.md`
and `${TIMESTAMP}` in the `**Date:**` field. This must match the iteration
number in `performance_measurement_results.json` and `roofline.json` from
this same pass through the loop.

---

## Step 1 — Observe the hot loop

Before consulting the catalog, gather facts about the actual code.
These observations are what get matched against catalog patterns.

### 1a. Find the hot function
```bash
# With perf (preferred):
perf report --stdio --no-children 2>/dev/null | head -30

# Fallback — gprof:
g++ -pg -O2 ... && ./binary && gprof ./binary gmon.out | head -30

# Fallback — valgrind callgrind:
valgrind --tool=callgrind --callgrind-out-file=cg.out ./binary
callgrind_annotate cg.out | head -50
```
Record: name of hot function, % of runtime it consumes.

### 1b. Disassemble the hot loop
```bash
HOT_FN="<name from 1a>"
objdump -d ./binary | awk "/^[0-9a-f]+ <${HOT_FN}>/{p=1} p{print} /^$/{if(p)exit}" | head -120
```
Record:
- SIMD registers used: `zmm` (AVX-512), `ymm` (AVX2), `xmm` (SSE), none (scalar)
- Memory access pattern: sequential (unit stride), strided, gather/scatter
- Loop structure: estimated depth, trip count if visible

### 1c. Compiler vectorisation report
```bash
# Recompile with feedback (do not keep this binary — rebuild properly after):
g++ -O3 -march=native -fopt-info-vec-missed -fopt-info-loop-optimized \
    -c <hot_source_file> 2>&1 | grep -v "^$" | head -40
```
Record: any "not vectorized" messages and their stated reason
(aliasing, loop-carried dependency, non-unit stride, function call, etc.)

### 1d. Check current compile flags
```bash
grep -E "CXXFLAGS|CXX_FLAGS|target_compile" Makefile CMakeLists.txt 2>/dev/null | head -10
```
Compare against `performance_measurement_results.json` compile_flags.

### 1e. Summarise observations
Before moving to Step 2, write a brief observation summary:
```
hot_function:        <name>
runtime_pct:         <N>%
simd_in_use:         none | xmm | ymm | zmm
inner_loop_stride:   unit | strided | indirect
vectorisation_blocker: <reason or none>
L1_miss_rate:        <from performance_measurement_results.json>
LLC_miss_rate:       <from performance_measurement_results.json>
IPC:                 <from performance_measurement_results.json or null>
tiling_present:      true | false
threads:             <from performance_measurement_results.json>
compile_flags_ok:      true | false
fp_variation_accepted: <from preparation phase — true | false | unknown>
dependency_class:      (filled in by Step 1f if OpenMP is a candidate)
```

### 1f. Dependency analysis (required before suggesting any OpenMP pattern)

Skip this sub-step if `threads > 1` (already parallelised) or if all
hypotheses under consideration are single-threaded optimisations.

For each candidate outer loop, determine whether iterations are independent:

```bash
# Compiler dependency report:
g++ -O3 -march=native -fopt-info-loop -fopt-info-loop-optimized \
    -fopt-info-loop-missed -c <hot_source_file> 2>&1 | grep -i "depend\|vect\|parallel"
```

Manually check the loop body for:

| Dependency type | Example | OpenMP safe? |
|----------------|---------|-------------|
| Read-only shared data | constants, lookup tables | ✅ yes |
| Each iteration writes distinct elements | `a[i] = f(i)` | ✅ yes → E1a |
| Accumulator written by all iterations | `sum += a[i]` | ✅ with reduction clause → E1b |
| Neighbour reads (stencil), write own cell | `a[i] = f(a[i-1], a[i+1])` from previous step | ✅ if reading previous-step values → E1c |
| Loop-carried write dependency | `a[i] = f(a[i-1])` same step | ❌ do not parallelise |
| Indirect/pointer writes with unknown aliasing | `a[idx[i]] = ...` | ❌ verify no conflicts first |

Record findings in the observation summary:
```
dependency_class: independent | reduction | geometric | loop_carried | unknown
reduction_var:    <var name or null>
halo_width:       <int or null>
fp_variation_accepted: <from preparation phase>
```

If `dependency_class = loop_carried` or `unknown`, do **not** suggest any
OpenMP pattern. Instead note this as a blocker in `hypotheses.md`.

---

## Step 2 — Match against catalog

Read `references/hypothesis-catalog.md`. For each pattern, check whether
the observations from Step 1 match its trigger conditions. Use the
pattern selection guide at the bottom of the catalog as a starting point.

Stop when you have 3–5 matching patterns. Prioritise:
1. Patterns whose triggers are unambiguously met
2. Patterns in the group indicated by `roofline.json` bound
3. Patterns not yet tried (per CHANGELOG.md)

Discard any pattern whose `hypothesis_id` appears in CHANGELOG.md with
a `GFLOPS_delta_pct < 5` outcome. Discard any that caused a regression.

---

## Step 3 — Instantiate hypotheses

For each selected catalog pattern, instantiate it with code-specific
parameters derived from the observations in Step 1. The parameters must
be complete enough that the act skill can apply the change mechanically
without reading the source code itself.

---

## Output — hypotheses.md

```markdown
# Hypotheses — Iteration ${ITER}
**Date:** ${TIMESTAMP}
**Current GFLOPS:** X.X  (Y.Y% of roofline ceiling)
**Bound:** compute | memory
**Hot function:** <name> (<N>% of runtime)

## H1
**hypothesis_id:** H-SIMD-1
**catalog_pattern:** C1 — enable_simd
**transform_type:** enable_simd
**expected_gain_x:** 3.0
**effort:** low
**Rationale:** No ymm/zmm registers in disassembly of hot_fn. CPU supports
AVX2 per target_environment_profile.json. Compiler report shows vectorisation
blocked by aliasing on args A and B.
**Parameters:**
  target_file: src/kernel.cpp
  target_function: compute_kernel
  simd_flags: ["-mavx2", "-mfma"]
  blockers_to_fix: ["add __restrict__ to args A, B, C"]
**Success criterion:** ymm registers appear in objdump AND GFLOPS_delta_pct >= 50
**Watch for:** If aliasing fix alone is insufficient, may need H-RESTRICT first.

## H2
**hypothesis_id:** H-RESTRICT-1
**catalog_pattern:** B1 — add_restrict_noalias
**transform_type:** add_restrict_noalias
**expected_gain_x:** 1.4
**effort:** low
**Rationale:** -fopt-info-vec-missed shows "may alias" on compute_kernel args.
**Parameters:**
  target_file: src/kernel.cpp
  target_function: compute_kernel
  pointer_args: ["A", "B", "C"]
**Success criterion:** GFLOPS_delta_pct >= 10
**Watch for:** Check correctness carefully — __restrict__ is undefined
behaviour if pointers actually do alias at runtime.

## H3
...
```

Every hypothesis **must** include `hypothesis_id`, `catalog_pattern`,
`transform_type`, `expected_gain_x`, `effort`, `Parameters`, and
`Success criterion`.
