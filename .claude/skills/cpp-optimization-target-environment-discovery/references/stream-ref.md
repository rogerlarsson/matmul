# STREAM Benchmark — Reference Notes

> Based on reference material from https://www.cs.virginia.edu/stream/ref.html  
> Original author: John D. McCalpin, University of Virginia  
> This is a derived summary for internal use in the cpp-optimization-skills
> collection. Per the STREAM license, results from this usage do not need
> to be labelled as official "STREAM benchmark results" since they are not
> published as benchmark comparisons.

---

## What STREAM measures

STREAM measures **sustainable memory bandwidth** (GB/s) for four simple
vector kernels. It is specifically designed to work with datasets much
larger than the available cache, so results reflect true DRAM bandwidth
rather than cache bandwidth.

The four kernels and their data volumes per iteration:

| Kernel | Operation | Bytes/iter | FLOP/iter |
|--------|-----------|-----------|----------|
| Copy  | `a = b`            | 16 | 0 |
| Scale | `a = q * b`        | 16 | 1 |
| Add   | `a = b + c`        | 24 | 1 |
| Triad | `a = b + q * c`    | 24 | 2 |

**Use the Triad result** as the bandwidth ceiling for the roofline model.
Triad is the most representative kernel for matmul workloads (two reads,
one write, one FMA per iteration).

---

## Array size rule

> **Each array must be at least 4× the size of the sum of all last-level
> caches used in the run, or 1 million elements — whichever is larger.**

Formula for double-precision (8 bytes per element):

```
min_elements = max(4 × L3_total_MB × 1024 × 1024 / 8,  1_000_000)
```

For a **single-threaded** run, `L3_total_MB` is the L3 size of one socket.  
For an **OpenMP multi-threaded** run sharing one L3, it is still one socket's L3.  
For **multi-socket** runs, multiply by the number of sockets used.

Examples:

| L3 size | Min elements | Min total memory (3 arrays × 8B) |
|---------|-------------|----------------------------------|
| 8 MB    | 4 M         | ~96 MB  |
| 20 MB   | 10 M        | ~240 MB |
| 32 MB   | 17 M        | ~408 MB |
| 64 MB   | 34 M        | ~816 MB |

The default `STREAM_ARRAY_SIZE` of 10 million covers L3 caches up to 20 MB.
Always override it at compile time for larger caches:

```bash
gcc -O3 -march=native -fopenmp \
    -DSTREAM_ARRAY_SIZE=<computed_value> \
    assets/stream.c -o /tmp/stream
```

---

## Compile options

| Goal | Flag |
|------|------|
| Basic optimisation | `-O3 -march=native` |
| Multi-threaded (recommended) | `-fopenmp` |
| Control thread count at runtime | `OMP_NUM_THREADS=N ./stream` |
| Single-precision instead of double | `-DSTREAM_TYPE=float` |
| Custom array size | `-DSTREAM_ARRAY_SIZE=N` |
| Custom repetition count | `-DNTIMES=20` |

---

## Reading the output

```
Function    Best Rate MB/s  Avg time     Min time     Max time
Copy:          XXXXX.X  ...
Scale:         XXXXX.X  ...
Add:           XXXXX.X  ...
Triad:         XXXXX.X  ...        ← use this value
```

Convert MB/s to GB/s: divide by 1000.  
STREAM reports MB/s using 1 MB = 10^6 bytes (not 2^20).

---

## License summary

- Free to use, redistribute, and modify.
- Results published as **"STREAM benchmark results"** must conform to the
  run rules (array size, unmodified source).
- Results from modified source or non-conforming runs must be labelled
  (e.g. "based on a variant of the STREAM benchmark code") if published.
- Internal use for hardware profiling requires no labelling.
