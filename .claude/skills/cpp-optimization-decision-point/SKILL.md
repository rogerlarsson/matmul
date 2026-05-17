---
name: cpp-optimization-decision-point
description: >
  The OODA Decide step. First evaluates stopping criteria and halts the loop
  if appropriate, committing a final summary to git. If continuing, selects
  exactly one hypothesis from hypotheses.md using a priority algorithm based
  on bottleneck class, foundational prerequisites, and expected gain divided
  by effort. Writes a structured decision.json consumed directly by
  cpp-optimization-code-transformation. Use every iteration after
  cpp-optimization-hypothesis-generation, before cpp-optimization-code-transformation.
metadata:
  ooda-phase: decide
  version: "1.1"
allowed-tools: Bash Read Write
---

# Decision Point

Run **every iteration**, after cpp-optimization-hypothesis-generation.
Writes `decision.json`. May halt the loop.

## Inputs
- `iteration.txt` — current iteration number (read at Step 0)
- `hypotheses.md`, `roofline.json`, `performance_measurement_results.json`,
  `CHANGELOG.md`, `target_environment_profile.json`

---

## Step 0 — Read iteration counter and capture timestamp
```bash
ITER=$(cat iteration.txt 2>/dev/null || echo 0)
TIMESTAMP=$(date -Iseconds)
echo "Iteration: ${ITER}  |  Timestamp: ${TIMESTAMP}"
```
Use `${ITER}` in the `iteration` field of `decision.json` and `${TIMESTAMP}`
in the `date` field. Do not write a hand-formatted date string.

## Step 1 — Evaluate stopping criteria

Check in order before scoring any hypothesis.

### Hard stop — near hardware ceiling
```
roofline.json: efficiency_pct >= 80
```
Within 20% of what the hardware allows. Stop.

### Hard stop — hypothesis list exhausted
All hypotheses in `hypotheses.md` have been tried (per `CHANGELOG.md`) or
were filtered as regressions. No path forward. Stop.

### Soft stop — diminishing returns
The last 3 consecutive entries in `CHANGELOG.md` each show
`GFLOPS_delta_pct < 5`. Surface to user before stopping:

```
Diminishing returns: last 3 iterations each produced < 5% gain.
Current efficiency: X.X% of roofline ceiling.
Untried hypotheses remaining: [list]
Options:
  (a) Stop — run use_library_reference for a final ceiling comparison
  (b) Continue with: [highest-scoring remaining hypothesis]
Awaiting input.
```

### If stopping — final git commit
```bash
git add -A
git commit -m "optimization-complete: GFLOPS=X.X efficiency=Y.Y%"
COMMIT=$(git rev-parse --short HEAD)
echo "Final commit: ${COMMIT}"
```
Write `decision.json` with `"action": "stop"`, `"commit": "${COMMIT}"`, and
no transformation fields. The act skill will record a final CHANGELOG entry
using this hash and exit.

---

## Step 2 — Select hypothesis (if continuing)

### 2a. Check for high-priority prerequisites

Some patterns must be in place before others yield results. Check whether
any of these foundational conditions apply and no prior CHANGELOG entry
shows them already addressed:

| Observation | High-priority pattern |
|-------------|----------------------|
| No `-O3` or `-march=native` in compile flags | `enable_compiler_optimizations` |
| No SIMD registers in hot loop disassembly | `enable_simd` |
| Compiler report shows aliasing blocker | `add_restrict_noalias` |
| Inner loop has non-unit memory stride | `reorder_loops` or `improve_data_layout` |

These are not matmul-specific rules — they are derived from the observation
summary in `hypotheses.md`. If any apply and have not been tried, select
that hypothesis immediately and skip scoring.

### 2b. Score remaining hypotheses

```
score = (expected_gain_x × 10) / effort_cost − already_tried_penalty
```

| Factor | Value |
|--------|-------|
| effort_cost: low | 1 |
| effort_cost: medium | 2 |
| effort_cost: high | 4 |
| tried before, < 5% gain | +5 penalty |
| tried before, regression | discard entirely |

Select the hypothesis with the highest score.

### 2c. Sanity check
- All `Parameters` fields are present and concrete?
- Does not duplicate the immediately preceding iteration?
- Reversible with `git stash` or equivalent?

If no hypothesis passes, treat as hard stop.

---

## Step 3 — Write decision.json

`decision.json` is the sole input to cpp-optimization-code-transformation.
It must be fully self-contained — the act skill reads nothing from
`hypotheses.md`.

Use `${ITER}` and `${TIMESTAMP}` captured in Step 0.

```json
{
  "iteration": "${ITER}",
  "date": "${TIMESTAMP}",
  "action": "transform",
  "hypothesis_id": "H-SIMD-1",
  "catalog_pattern": "C1 — enable_simd",
  "transform_type": "enable_simd",
  "rationale": "No ymm in disassembly. AVX2 available. Aliasing blocker confirmed.",
  "parameters": {
    "target_file": "src/kernel.cpp",
    "target_function": "compute_kernel",
    "simd_flags": ["-mavx2", "-mfma"],
    "blockers_to_fix": ["add __restrict__ to args A, B, C"]
  },
  "success_criterion": "ymm in objdump AND GFLOPS_delta_pct >= 50",
  "watch_for": "If aliasing fix alone insufficient, try add_restrict_noalias first.",
  "git_commit_message": "iter-${ITER}: enable_simd AVX2 on compute_kernel"
}
```

For a stop decision:
```json
{
  "iteration": "${ITER}",
  "date": "${TIMESTAMP}",
  "action": "stop",
  "commit": "${COMMIT}",
  "rationale": "efficiency_pct=83.1, above 80% ceiling threshold.",
  "git_commit_message": "optimization-complete: GFLOPS=48.2 efficiency=83.1%"
}
```

---

## Notes
- One change per iteration. Combining two makes causality impossible to determine.
- The `git_commit_message` field is written here so the act skill commits
  consistently without improvising a message.
- The high-priority prerequisites in Step 2a are derived from the
  observation summary in `hypotheses.md`, not hardcoded assumptions
  about the code structure.
