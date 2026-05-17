---
name: cpp-optimization-ooda-loop
description: >
  Entry point for iterative C++ performance optimization using the
  Observe-Orient-Decide-Act (OODA) loop. Describes the full optimization
  workflow, the role of each subskill, the shared state files they exchange,
  and when to stop. Load this skill first when starting or resuming a C++
  optimization project. It will direct you to the correct subskill for each
  phase.
metadata:
  ooda-phase: orchestrator
  version: "1.1"
allowed-tools: Read
---

# C++ Optimization — OODA Loop

This skill is the **entry point and orchestrator**. It does not execute
code itself — it tells you which subskill to invoke and when.

---

## The loop at a glance

```
┌──────────────────────────────────────────────────────────────────────┐
│  Run ONCE                                                            │
│  cpp-optimization-target-environment-discovery                       │
│  → writes target_environment_profile.json                            │
└──────────────────────────┬───────────────────────────────────────────┘
                           │
          ┌────────────────▼────────────────┐
          │            OBSERVE              │  ← run every iteration
          │  cpp-optimization-              │
          │    performance-measurement      │  → performance_measurement_results.json
          │  cpp-optimization-roofline      │  → roofline.json
          └────────────────┬────────────────┘
                           │
          ┌────────────────▼────────────────┐
          │             ORIENT              │  ← run every iteration
          │  cpp-optimization-              │
          │    hypothesis-generation        │  → hypotheses.md
          └────────────────┬────────────────┘
                           │
          ┌────────────────▼────────────────┐
          │             DECIDE              │  ← run every iteration
          │  cpp-optimization-              │
          │    decision-point               │  → decision.json
          └────────────────┬────────────────┘
                           │
          ┌────────────────▼────────────────┐
          │              ACT                │  ← run every iteration
          │  cpp-optimization-              │
          │    code-transformation          │  → updated source + CHANGELOG.md
          └────────────────┬────────────────┘
                           │
                    loop back to OBSERVE
```

---

## Shared state files

These files are the memory of the loop. Each skill reads the outputs
of the previous skill and writes its own.

| File | Written by | Read by |
|------|-----------|---------|
| `iteration.txt` | initialised to `0` at project start; incremented by cpp-optimization-code-transformation at the end of every iteration | cpp-optimization-performance-measurement, cpp-optimization-roofline, cpp-optimization-hypothesis-generation, cpp-optimization-decision-point — all read it at their first step to tag output with the correct iteration number |
| `target_environment_profile.json` | cpp-optimization-target-environment-discovery | cpp-optimization-performance-measurement, cpp-optimization-roofline, cpp-optimization-hypothesis-generation, cpp-optimization-code-transformation |
| `performance_measurement_results.json` | cpp-optimization-performance-measurement | cpp-optimization-roofline, cpp-optimization-hypothesis-generation, cpp-optimization-decision-point |
| `roofline.json` | cpp-optimization-roofline | cpp-optimization-hypothesis-generation, cpp-optimization-decision-point |
| `hypotheses.md` | cpp-optimization-hypothesis-generation | cpp-optimization-decision-point |
| `decision.json` | cpp-optimization-decision-point | cpp-optimization-code-transformation |
| `CHANGELOG.md` | initialised from `assets/CHANGELOG.md` at project start; appended by cpp-optimization-code-transformation | cpp-optimization-hypothesis-generation (history filter) |

---

## Phase guide — when to use each skill

### cpp-optimization-target-environment-discovery
**When:** Once, at the very start of a project, or when moving to a
different machine.
**What it does:** Fingerprints the CPU (SIMD extensions, cache sizes,
peak bandwidth), checks for GCC, perf, and valgrind. Writes
`target_environment_profile.json`.
**Skip if:** `target_environment_profile.json` already exists and the
machine hasn't changed.

---

### cpp-optimization-performance-measurement  *(Observe)*
**When:** First thing every iteration, before generating any hypotheses.
**What it does:** Builds the code with profiling flags, runs it under
`perf stat` or `/usr/bin/time`, records GFLOP/s and cache miss rates,
writes `performance_measurement_results.json`.
**Key output:** `GFLOPS` — the single number tracked across iterations.

---

### cpp-optimization-roofline  *(Observe)*
**When:** Every iteration, immediately after cpp-optimization-performance-measurement.
**What it does:** Measures peak compute and memory bandwidth, computes
arithmetic intensity of the current code, determines whether the
bottleneck is compute or memory, quantifies the gap to the hardware
ceiling. Writes `roofline.json`.
**Key outputs:** `bound` (compute|memory), `efficiency_pct`, `headroom_x`.
**Use it to answer:** "How much headroom is left, and what kind of
optimisation will close it?"

---

### cpp-optimization-hypothesis-generation  *(Orient)*
**When:** Every iteration, after both Observe skills have run.
**What it does:** Analyses disassembly, cache miss rates, compiler
vectorisation reports, and `CHANGELOG.md` history to produce a ranked
list of concrete, testable code transformation hypotheses. Writes
`hypotheses.md`.
**Produces 3–5 hypotheses max.** Don't generate more than you can act on.

---

### cpp-optimization-decision-point  *(Decide)*
**When:** Every iteration, after cpp-optimization-hypothesis-generation.
**What it does:** Selects exactly one hypothesis using a priority
algorithm (fix foundations first: vectorisation → blocking → loop order;
then score by expected gain / effort). Writes `decision.json` with
rationale, success criterion, and rollback plan.
**Rule:** One change per iteration. Combining two makes causality
impossible to determine.

---

### cpp-optimization-code-transformation  *(Act)*
**When:** Every iteration, after cpp-optimization-decision-point.
**What it does:** Applies the selected transformation (blocking, SIMD,
loop reorder, transpose, etc.), rebuilds, verifies correctness, runs
a quick timing check, commits, and appends the outcome to `CHANGELOG.md`.
**Then:** Immediately return to cpp-optimization-performance-measurement.

---

## Stopping criteria

Stop the loop when any of these are true:

1. `efficiency_pct` in `roofline.json` exceeds **80%** of the
   attainable ceiling — you are close to what the hardware allows.
2. No hypothesis in `hypotheses.md` scores above zero after applying
   the decision algorithm — all obvious paths are exhausted.
3. The last **3 iterations** each produced less than **5% GFLOP/s
   improvement** — diminishing returns.

When stopping, add a BLAS reference run (`H-BLAS`) to
`CHANGELOG.md` so the final speedup is expressed relative to an
optimised library baseline.

---

## Quick-start checklist

### Preparation (do once before the first iteration)

```
[ ] GIT: Ensure the project is in a git repository before anything else.
    The skills use git at every iteration for checkpoints, rollbacks, and
    commit hash tracking — they will fail on a bare directory.

    If starting from an existing repo:
      git clone <url> && cd <project>

    If starting from a zip or archive:
      unzip <project>.zip && cd <project>
      git init
      git add -A
      git commit -m "baseline: original source before optimization"

    If the directory already exists but has no .git:
      cd <project>
      git init
      git add -A
      git commit -m "baseline: original source before optimization"

    Verify — MUST PASS before proceeding:
      git log --oneline | head -1
    Expected output: a commit hash followed by a message, e.g.
      a1b2c3d baseline: original source before optimization
    If this command fails or produces no output, stop immediately and
    tell the user:
      "No baseline commit found. Please run:
         git init && git add -A && git commit -m 'baseline'
       then restart the preparation checklist."
    Do not proceed to the next checklist item until this check passes.
    Do not attempt to self-heal by running git init — surface it to the
    user so they can confirm the correct directory and commit message.

[ ] SURVEY: Understand the codebase before touching it:
    - Is the code well-structured or tangled (hard to isolate hot loops)?
    - What external libraries does it use? Are parallel versions available?
    - Is there existing documentation? Is it current?
    - Who are the domain experts / original authors — are they available?
    - What target architecture(s) will the optimized code run on?

[ ] FLOATING-POINT: Assess numerical sensitivity before parallelising:
    - Does any loop impose a specific reduction order for correctness?
    - Will users accept small FP differences from reordered operations?
    - Document the agreed acceptable variation (e.g. "last 3 significant
      figures must match") — this constrains which transforms are safe.
    - Transformations that may change FP results: add_openmp, fuse_fma,
      enable_compiler_optimizations with -ffast-math.

[ ] TESTING: Establish a correctness baseline before any changes:
    - Identify or create a test that exercises the hot path with known output
    - Automate the test so it can be re-run after every single transformation
    - Run it now and record the baseline output (checksums, key values)
    - Commit this test to the repo: git add tests/ && git commit -m "add baseline test"

[ ] Run cpp-optimization-target-environment-discovery
[ ] Confirm target_environment_profile.json looks correct
[ ] If CHANGELOG.md does not exist, copy assets/CHANGELOG.md to the project
    root and fill in the header fields (project name, repo, date, baseline
    description, target environment)
[ ] Initialise iteration counter:
      echo 0 > iteration.txt
    This file is the shared iteration counter. Every skill reads it to tag
    its output; cpp-optimization-code-transformation increments it at the
    end of each iteration. Do not edit it by hand.
```

### Optimization loop

```
[ ] Run cpp-optimization-performance-measurement  (establishes iteration 0 baseline)
[ ] Fill in iteration 0 block in CHANGELOG.md with the measured values
[ ] Run cpp-optimization-roofline
[ ] Run cpp-optimization-hypothesis-generation
[ ] Run cpp-optimization-decision-point
[ ] Run cpp-optimization-code-transformation  (runs test suite after every change)
[ ] Loop back to cpp-optimization-performance-measurement
```
