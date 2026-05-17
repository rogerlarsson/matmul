/**
 * matmul.cpp
 *
 * Serial matrix multiplication (row-major, cache-friendly ikj loop order)
 * with brute-force verification: independently recomputes A*B and compares
 * every element of the result against C within a small epsilon.
 *
 * Build:  see Makefile
 * Usage:  ./matmul [N [seed]]
 *           N    – matrix dimension (default 512)
 *           seed – RNG seed       (default 42)
 */

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <random>
#include <span>
#include <stdexcept>
#include <vector>

// ---------------------------------------------------------------------------
// Matrix type
// ---------------------------------------------------------------------------

class Matrix {
public:
    using value_type = double;

    Matrix(std::size_t rows, std::size_t cols)
        : rows_(rows), cols_(cols), data_(rows * cols, 0.0) {}

    // Element access
    [[nodiscard]] value_type& at(std::size_t r, std::size_t c)
    { return data_[r * cols_ + c]; }

    [[nodiscard]] const value_type& at(std::size_t r, std::size_t c) const
    { return data_[r * cols_ + c]; }

    [[nodiscard]] std::size_t rows() const { return rows_; }
    [[nodiscard]] std::size_t cols() const { return cols_; }

    // Raw span over the underlying storage (useful for BLAS-style passes)
    [[nodiscard]] std::span<value_type>       span()       { return data_; }
    [[nodiscard]] std::span<const value_type> span() const { return data_; }

    // Fill with values produced by a generator
    template<typename Gen>
    void fill(Gen&& gen) {
        std::generate(data_.begin(), data_.end(), std::forward<Gen>(gen));
    }

private:
    std::size_t rows_, cols_;

    // Row-major storage: the 2D matrix is flattened into a 1D array row by row.
    //
    //   Matrix:        Memory:
    //   1  2  3
    //   4  5  6   →   [1, 2, 3, 4, 5, 6, 7, 8, 9]
    //   7  8  9
    //
    // Element [i][j] lives at index i * cols + j.
    // Neighbouring elements in the same row are adjacent in memory.
    // This is the default layout in C and C++ (contrast: Fortran and MATLAB
    // use column-major, where neighbouring elements in the same *column* are
    // adjacent instead).
    std::vector<value_type> data_;
};

// ---------------------------------------------------------------------------
// Multiply:  C = A * B   (ikj loop order)
//
// CPUs fetch memory in cache lines (64 bytes = 8 doubles). Sequential access
// reuses the loaded line; strided access causes a cache miss per step.
//
// Naive ijk steps B[k][j] down a column in the inner loop — one full row-width
// apart in memory, so for a 512-column matrix that's a 4 KB jump — a cache miss every step.
//
// ikj swaps j and k, giving the inner j loop three sequential streams:
//   A[i][k]  — scalar, hoisted into a register for the entire j sweep
//   B[k][j]  — read sequentially across row k                          ✓
//   C[i][j]  — written sequentially across row i                       ✓
//             row i of C stays hot in cache across all k passes —
//             each element is accumulated into k times without eviction ✓
//
// This works because the terms of C[i][j] = Σ_k A[i][k]·B[k][j] are fully
// independent — k can accumulate in any order, so we are free to pick the
// order that suits the hardware. ikj and ijk produce identical results.
// ---------------------------------------------------------------------------

[[nodiscard]] Matrix multiply(const Matrix& A, const Matrix& B)
{
    if (A.cols() != B.rows())
        throw std::invalid_argument("Incompatible dimensions for multiplication");

    const std::size_t M = A.rows(), K = A.cols(), N = B.cols();
    Matrix C(M, N);

    constexpr std::size_t BLOCK = 128;

    #pragma omp parallel for schedule(static)
    for (std::size_t ii = 0; ii < M; ii += BLOCK)
        for (std::size_t kk = 0; kk < K; kk += BLOCK)
            for (std::size_t jj = 0; jj < N; jj += BLOCK) {
                const std::size_t i_end = std::min(ii + BLOCK, M);
                const std::size_t k_end = std::min(kk + BLOCK, K);
                const std::size_t j_end = std::min(jj + BLOCK, N);
                for (std::size_t i = ii; i < i_end; ++i)
                    for (std::size_t k = kk; k < k_end; ++k) {
                        const double a_ik = A.at(i, k);
                        for (std::size_t j = jj; j < j_end; ++j)
                            C.at(i, j) += a_ik * B.at(k, j);
                    }
            }
    return C;
}

// ---------------------------------------------------------------------------
// Brute-force verification
// ---------------------------------------------------------------------------

/**
 * verify_brute
 *
 * Recomputes A*B independently (same ikj order) and checks every element
 * of the result against C.  An element passes if it agrees to within:
 *
 *   |ref[i][j] - C[i][j]| <= eps_abs + eps_rel * |ref[i][j]|
 *
 * The combined absolute+relative tolerance handles both near-zero entries
 * and large-magnitude ones without a single magic constant.
 *
 * Cost: O(n³) — identical to the multiplication itself.
 * Returns true if all elements agree, false on the first mismatch.
 */
[[nodiscard]] bool verify_brute(
    const Matrix& A,
    const Matrix& B,
    const Matrix& C,
    double eps_abs = 1e-9,
    double eps_rel = 1e-6)
{
    if (A.rows() != C.rows() || B.cols() != C.cols() || A.cols() != B.rows())
        throw std::invalid_argument("Dimension mismatch in brute-force verify");

    const std::size_t M = A.rows(), K = A.cols(), N = B.cols();

    for (std::size_t i = 0; i < M; ++i) {
        for (std::size_t j = 0; j < N; ++j) {
            double ref = 0.0;
            for (std::size_t k = 0; k < K; ++k)
                ref += A.at(i, k) * B.at(k, j);

            const double tol = eps_abs + eps_rel * std::abs(ref);
            if (std::abs(ref - C.at(i, j)) > tol)
                return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static void print_stats(const Matrix& A, const Matrix& B, const Matrix& C,
                        double elapsed_ms)
{
    const double n = static_cast<double>(A.rows());
    const double flops   = 2.0 * n * n * n;               // 2n³ for square
    const double gflops  = flops / (elapsed_ms * 1e6);     // ÷ (ms → s → G)

    std::cout << std::fixed << std::setprecision(3)
              << "  Dimensions : (" << A.rows() << " × " << A.cols() << ")"
              << " × "
              << "(" << B.rows() << " × " << B.cols() << ")"
              << " → "
              << "(" << C.rows() << " × " << C.cols() << ")" << "\n"
              << "  Time       : " << elapsed_ms << " ms\n"
              << "  Throughput : " << gflops     << " GFLOP/s\n";
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

int main(int argc, char* argv[])
{
    std::size_t N    = 512;
    std::size_t seed = 42;

    if (argc > 1) N    = static_cast<std::size_t>(std::stoul(argv[1]));
    if (argc > 2) seed = static_cast<std::size_t>(std::stoul(argv[2]));

    std::cout << "Serial Matrix Multiplication  (C++20, ikj order)\n"
              << "================================================\n";

    // Initialise matrices with uniform random values in [-1, 1]
    std::mt19937_64             rng(seed);
    std::uniform_real_distribution<double> dist(-1.0, 1.0);

    Matrix A(N, N), B(N, N);
    A.fill([&]{ return dist(rng); });
    B.fill([&]{ return dist(rng); });

    // --- Multiplication -------------------------------------------------
    std::cout << "\n[1] Multiplying " << N << "×" << N << " matrices...\n";
    const auto t0 = std::chrono::high_resolution_clock::now();
    Matrix C = multiply(A, B);
    const auto t1 = std::chrono::high_resolution_clock::now();

    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(t1 - t0).count();

    print_stats(A, B, C, elapsed_ms);

    // --- Verification ---------------------------------------------------
    std::cout << "\n[2] Verifying with brute-force recomputation...\n";
    const auto v0 = std::chrono::high_resolution_clock::now();
    const bool ok = verify_brute(A, B, C);
    const auto v1 = std::chrono::high_resolution_clock::now();

    const double verify_ms =
        std::chrono::duration<double, std::milli>(v1 - v0).count();

    std::cout << "  Result     : " << (ok ? "PASS ✓" : "FAIL ✗") << "\n"
              << "  Verify time: " << verify_ms << " ms\n";

    // --- Sanity: corrupt C and re-verify --------------------------------
    std::cout << "\n[3] Corruption test (injecting error at C[0][0])...\n";
    C.at(0, 0) += 999.0;
    const bool bad = verify_brute(A, B, C);
    std::cout << "  Result     : " << (!bad ? "FAIL detected ✓" : "NOT detected ✗")
              << "\n";

    return (ok && !bad) ? EXIT_SUCCESS : EXIT_FAILURE;
}
