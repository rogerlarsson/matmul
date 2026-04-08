# matmul

A clean, well-documented baseline for **serial matrix multiplication in C++20**,
intended as a starting point for benchmarking, parallelisation experiments, and
algorithm comparisons.

## Features

| | |
|---|---|
| **Algorithm** | Row-major *ikj* loop order for optimal cache reuse on B |
| **Verification** | Brute-force recomputation with per-element absolute+relative tolerance |
| **Language** | C++20 (`std::span`, `[[nodiscard]]`, range algorithms) |
| **Build** | Single `Makefile`, no external dependencies |

## Requirements

| Tool | Minimum version | Provided by |
|------|----------------|-------------|
| GCC  | 11             | Ubuntu 22.04 `build-essential` |
| Make | 4.3            | Ubuntu 22.04 `build-essential` |

Ubuntu 22.04 LTS and 24.04 LTS both satisfy these requirements out of the box.

```bash
sudo apt install build-essential   # if not already installed
```

## Build

```bash
# Optimised release build (default)
make

# Debug build with AddressSanitizer + UBSan
make debug
```

## Run

```bash
# Default: 512×512, seed 42
./matmul

# Custom size and seed
./matmul 1024 123
```

### Example output

```
Serial Matrix Multiplication  (C++20, ikj order)
================================================

[1] Multiplying 512×512 matrices...
  Dimensions : (512 × 512) × (512 × 512) → (512 × 512)
  Time       : 213.847 ms
  Throughput : 1.261 GFLOP/s

[2] Verifying with brute-force recomputation...
  Result     : PASS ✓
  Verify time: 428.611 ms

[3] Corruption test (injecting error at C[0][0])...
  Result     : FAIL detected ✓
```

## Make targets

| Target | Description |
|--------|-------------|
| `make` / `make all` | Release build with `-O3 -march=native` |
| `make debug` | Debug build with ASan + UBSan |
| `make reference` | Plain `-O3` baseline — run once on a clean clone before any optimisation work |
| `make bench` | Sweep over N = 128, 256, 512, 1024 |
| `make test` | Run built-in self-test at N = 256 |
| `make clean` | Remove binaries |

## Verification

`verify_brute` independently recomputes A×B (same ikj loop order) and compares
every element of the result against C using a combined tolerance:

```
|ref[i][j] - C[i][j]|  <=  eps_abs + eps_rel * |ref[i][j]|
```

The absolute term (`1e-9`) catches near-zero entries; the relative term (`1e-6`)
scales with magnitude so large values don't produce spurious failures.
The first mismatching element causes an immediate `false` return.

Cost: O(n³) — same as the multiplication itself, so verification doubles total
runtime. That's the honest price of certainty.

## Performance Optimisation Opportunities

- [ ] OpenMP parallelisation (`-fopenmp`, `#pragma omp parallel for`)
- [ ] SIMD intrinsics (AVX2 / AVX-512)
- [ ] Blocked / tiled algorithm to improve L2/L3 cache utilisation
- [ ] BLAS comparison (`cblas_dgemm`)
- [ ] CUDA / HIP GPU port

## License

MIT
