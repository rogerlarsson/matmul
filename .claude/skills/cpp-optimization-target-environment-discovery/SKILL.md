---
name: cpp-optimization-target-environment-discovery
description: >
  Profiles the host machine's CPU, cache hierarchy, SIMD capabilities, and
  available profiling toolchain (perf, GCC, valgrind, likwid). Run once at the
  start of a C++ optimization project. Writes target_environment_profile.json consumed by all
  other OODA optimization skills. Use when starting performance optimization,
  setting up a new machine, or when target_environment_profile.json is missing or stale.
compatibility: Requires bash, lscpu, gcc/g++, jq. perf and numactl are recommended. Linux x86-64 or ARM.
metadata:
  ooda-phase: observe
  run-once: "true"
  version: "1.1"
allowed-tools: Bash Read Write
---

# O1 — Hardware & Software Discovery

Run **once** at the start of a project. Writes `target_environment_profile.json` to the
project working directory. All other OODA skills read this file.

## Steps

### 0. OS and kernel identification
**Prerequisites:** none — always runnable.
```bash
cat /etc/os-release
uname -r
uname -m
```
Record: `NAME`, `VERSION_ID`, and `ID` from `/etc/os-release` (e.g. `ubuntu`, `rocky`, `rhel`),
kernel version from `uname -r`, and machine architecture from `uname -m`
(e.g. `x86_64`, `aarch64`).

`jq` is required by Step 4 to parse cache sizes. Install it now if missing:
- Ubuntu:      `sudo apt install jq`
- Rocky Linux: `sudo dnf install jq`

On ARM, subsequent steps differ:
- Step 1: replace `/proc/cpuinfo` flag parsing with `sysctl hw.optional` (Apple Silicon)
  or `cat /proc/cpuinfo | grep -i "features\|cpu part"` (Linux ARM/aarch64)
- Step 1: look for `neon`, `sve`, `sve2` instead of AVX/FMA/AVX-512

---

### 1. CPU identity and SIMD flags
**Prerequisites:** none — `lscpu` is part of `util-linux`, present on all supported distros.
```bash
lscpu
cat /proc/cpuinfo | grep -E "model name|flags" | sort -u
```
Record: vendor, model name, architecture, SIMD extensions
(SSE4.2, AVX, AVX2, FMA, AVX-512, AMX).

---

### 2. Cache hierarchy
**Prerequisites:** none.
```bash
lscpu | grep -i cache
for d in /sys/devices/system/cpu/cpu0/cache/index*/; do
  echo "--- $d ---"
  cat "$d/level" "$d/type" "$d/size" "$d/line_size" \
      "$d/ways_of_associativity" 2>/dev/null
done
```
Record L1i, L1d, L2, L3 sizes and line sizes.
These are the blocking targets used by the ACT skill.

---

### 3. Compiler toolchain
**Prerequisites:** `gcc`/`g++` are **required** — this skill cannot proceed without them.
```bash
gcc --version && g++ --version
g++ -v 2>&1 | grep -E "Target|Configured"
```
If missing:
- Ubuntu:      `sudo apt install build-essential`
- Rocky Linux: `sudo dnf install gcc gcc-c++ make`

---

### 4. Memory bandwidth — build and run STREAM
**Prerequisites: none — the STREAM source is bundled at `assets/stream.c`.
No network access or download is required. `gcc` (Step 3) and `jq` (Step 0) must be
available, but both are already confirmed by this point.**

STREAM measures sustainable DRAM bandwidth using kernels that operate on arrays
much larger than L3 cache. The run rules require each array to be at least 4× the
last-level cache size so that data is genuinely fetched from DRAM, not served from
cache. See `references/stream-ref.md` for full array-size guidance and license notes.

**4a. Compute array size and build:**
```bash
# Array size formula: 4 × L3_MB × 1MB / 8 bytes, rounded up to nearest 1M element
L3_MB=$(jq '.cache.L3_MB' target_environment_profile.json)
ARRAY_SIZE=$(( ( (4 * L3_MB * 1024 * 1024 / 8) + 999999 ) / 1000000 * 1000000 ))
echo "Using STREAM_ARRAY_SIZE=${ARRAY_SIZE} (L3=${L3_MB} MB)"

# Source is at assets/stream.c — compile directly, no download needed
gcc -O3 -march=native -fopenmp \
    -DSTREAM_ARRAY_SIZE=${ARRAY_SIZE} \
    assets/stream.c -o /tmp/stream
```

**4b. Single-core bandwidth** — used as the roofline ceiling for single-threaded code:
```bash
OMP_NUM_THREADS=1 /tmp/stream 2>&1 | tee /tmp/stream_1core.txt
```
Record the `Triad` result in MB/s, divide by 1000, write as `peak_membw_1core_GBs`.

**4c. All-core bandwidth** — used as the roofline ceiling for OpenMP/multi-threaded code:
```bash
OMP_NUM_THREADS=$(nproc) /tmp/stream 2>&1 | tee /tmp/stream_allcore.txt
```
Record the `Triad` result in MB/s, divide by 1000, write as `peak_membw_allcore_GBs`.

The Triad kernel (`a = b + scalar*c`) is the most representative for matmul
workloads as it involves two reads and one write per iteration.

---

### 5. NUMA topology
**Prerequisites:** `numactl` recommended; `lscpu` fallback always available.
```bash
numactl --hardware 2>/dev/null || lscpu | grep -i numa
```
If `numactl` is missing:
- Ubuntu:      `sudo apt install numactl`
- Rocky Linux: `sudo dnf install numactl`

If `numactl` is unavailable the `lscpu` fallback still records NUMA node count.

---

### 6. Performance counter tooling
**Prerequisites:** none — check availability, proceed regardless of outcome.
```bash
perf --version
cat /proc/sys/kernel/perf_event_paranoid
```
If `perf` is missing:
- Ubuntu:      `sudo apt install linux-tools-$(uname -r) linux-tools-generic`
- Rocky Linux: `sudo dnf install perf`

If `perf_event_paranoid > 1`, hardware counters are restricted.
Set `has_hw_counters: false` — the measurement skill falls back to
`/usr/bin/time` and valgrind.

---

### 7. Optional tools
**Prerequisites:** none — check availability, proceed regardless of outcome.
```bash
which valgrind && valgrind --version
which likwid-perfctr && likwid-perfctr --version
```
`valgrind` provides cache simulation as a fallback when hardware counters are
unavailable. If missing:
- Ubuntu:      `sudo apt install valgrind`
- Rocky Linux: `sudo dnf install valgrind`

`likwid` provides advanced hardware counter access. If missing:
- Ubuntu:      `sudo apt install likwid`
- Rocky Linux: not available in standard repos or EPEL — build from source:
  `git clone https://github.com/RRZE-HPC/likwid && cd likwid && make && sudo make install`

---

### 8. Write target_environment_profile.json

Write the following JSON to `target_environment_profile.json` in the project root.
Fill in every field from the steps above — **no field should be left `null` after
this step except `peak_gflops_dp`**, which is measured by the roofline skill.
`peak_membw_1core_GBs` and `peak_membw_allcore_GBs` come from Step 4 and must
be populated now.

```json
{
  "os_name": "Ubuntu",
  "os_version": "22.04",
  "os_id": "ubuntu",
  "kernel_version": "5.15.0-91-generic",
  "arch": "x86_64",
  "cpu_model": "...",
  "simd": ["AVX2", "FMA"],
  "cache": {
    "L1d_KB": 32, "L1d_line_B": 64,
    "L2_KB": 256, "L2_line_B": 64,
    "L3_MB": 12,  "L3_line_B": 64
  },
  "peak_gflops_dp": null,
  "peak_membw_1core_GBs": "<Triad MB/s from Step 4b ÷ 1000>",
  "peak_membw_allcore_GBs": "<Triad MB/s from Step 4c ÷ 1000>",
  "peak_membw_stream_array_size": "<ARRAY_SIZE used in Step 4a>",
  "gcc_version": "13.2",
  "perf_paranoid": 2,
  "has_perf": true,
  "has_hw_counters": false,
  "has_valgrind": false,
  "has_likwid": false
}
```

`peak_gflops_dp` is the only field intentionally left `null` here — it is
confirmed and written by the cpp-optimization-roofline skill using a microbenchmark
run against the actual binary. All other fields must be filled in before
proceeding to the next skill.

## Notes
- On shared/cloud VMs `perf_paranoid` is often 3; note this and
  proceed with software counters only.
- STREAM on a VM measures guest-visible bandwidth, which is typically lower than
  bare-metal. This is the correct value to use — it reflects what your code
  will actually see. Do not substitute a bare-metal spec-sheet figure.
