# cpp-optimization-skills

A collection of [Agent Skills](https://agentskills.io) for iterative C++
performance optimization, structured around the
**Observe → Orient → Decide → Act (OODA)** loop.

## Skills in this collection

| Skill | OODA phase | Version | Run |
|-------|-----------|---------|-----|
| `cpp-optimization-ooda-loop` | Orchestrator | 1.1 | Load first — describes the full workflow |
| `cpp-optimization-target-environment-discovery` | Observe (once) | 1.1 | Once per machine |
| `cpp-optimization-performance-measurement` | Observe | 1.1 | Every iteration |
| `cpp-optimization-roofline` | Observe | 1.1 | Every iteration |
| `cpp-optimization-hypothesis-generation` | Orient | 1.1 | Every iteration |
| `cpp-optimization-decision-point` | Decide | 1.1 | Every iteration |
| `cpp-optimization-code-transformation` | Act | 1.1 | Every iteration |

## Shared state

Skills communicate through files in the project working directory:

```
iteration.txt                        ← current iteration counter (int); owned by code-transformation
target_environment_profile.json      ← machine fingerprint (CPU, cache, SIMD, tools, STREAM bandwidth)
performance_measurement_results.json ← timing + cache miss rates for current code
roofline.json                        ← compute/memory bound analysis
hypotheses.md                        ← ranked list of candidate transformations
decision.json                        ← selected transformation + rationale + commit hash
CHANGELOG.md                         ← history of all iterations, outcomes, and commit hashes
```

`iteration.txt` is the authoritative iteration counter. It is initialised to
`0` before the first run and incremented by `cpp-optimization-code-transformation`
at the end of each successful iteration. All other skills read it at their first
step to tag their output with the correct iteration number. Do not edit it by hand.

## Prerequisites

Before loading any skill, the project directory must be a git repository with at
least one commit. The skills use git at every iteration for pre-transformation
checkpoints, rollbacks, and commit hash tracking — they will fail on a bare
directory. See the quick-start checklist in `cpp-optimization-ooda-loop` for the
exact setup steps covering clone, zip, and bare-directory starting points.

## Usage

Load the `cpp-optimization-ooda-loop` skill first — it describes the full
workflow and directs the agent to each subsequent skill in the right order.

### Claude Code

Skills are loaded from `~/.claude/skills/` (personal, all sessions) or
`.claude/skills/` inside a project (project-local only).

```bash
# Option A — personal skills, available in every Claude Code session:
cp -r cpp-optimization-skills/* ~/.claude/skills/

# Option B — project-local, only in this repo:
mkdir -p .claude/skills
cp -r cpp-optimization-skills/* .claude/skills/
```

Claude Code reads each skill's `name` and `description` frontmatter at
startup and loads the full `SKILL.md` body only when the skill is relevant.
You can also invoke skills directly as slash commands:
```
/cpp-optimization-ooda-loop
```

### Other agents (goose, opencode, and others)

These tools follow the same agentskills.io open standard and use the same
SKILL.md format, but skill directory locations vary per tool. Check your
agent's documentation for the correct path — once the skill directories are
placed there, the agent discovers them automatically at startup.

### LangChain Deep Agents

> **TODO:** Expand this section with a full worked example.
> Reference: https://docs.langchain.com/oss/python/deepagents/skills

The SKILL.md format used here is fully compatible with LangChain Deep Agents,
which also follow the agentskills.io open standard. The main difference from
Claude Code is that skills are passed programmatically rather than discovered
from a filesystem directory.

Key points to cover when expanding this section:

- Skills are passed via `skills=["/path/to/cpp-optimization-skills/"]` in
  `create_deep_agent()`. Three backend options exist: `StateBackend` (default,
  virtual filesystem — skill files must be seeded via `invoke(files={...})`),
  `StoreBackend`, and `FilesystemBackend` (reads from disk directly, simplest
  for local use).
- `FilesystemBackend` is the most straightforward for local optimization work:
  ```python
  from deepagents import create_deep_agent
  from deepagents.backends.filesystem import FilesystemBackend

  agent = create_deep_agent(
      backend=FilesystemBackend(root_dir="/path/to/project"),
      skills=["/path/to/cpp-optimization-skills/"],
  )
  ```
- Subagents (e.g. a dedicated measurement subagent, a hypothesis subagent) can
  each receive their own subset of skills — skill state is fully isolated between
  the main agent and subagents.
- Source precedence: if multiple skill paths contain a skill with the same name,
  the last one in the list wins.

## Compatibility

- Linux x86-64 (primary) or ARM
- GCC/G++ toolchain
- git (required)
- Recommended: `perf`, `valgrind`, `numactl`
- Bundled: STREAM benchmark source (`assets/stream.c`) — no download required
