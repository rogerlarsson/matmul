# ---------------------------------------------------------------------------
# Makefile – serial matrix multiplication
#
# Targets
#   all       build optimised release binary (default)
#   debug     build with sanitisers + debug info
#   reference baseline measurement — plain -O3, no arch/unroll/ffast-math,
#             always rebuilds from source. run once on a clean clone to
#             establish the baseline before any optimisation work.
#   bench     run a quick benchmark sweep over several matrix sizes
#   test      run the built-in self-test (corruption detection)
#   clean     remove build artefacts
#
# Requirements: GCC ≥ 11  (C++20 full support; Ubuntu 22.04+)
#               GNU Make  ≥ 4.3
# ---------------------------------------------------------------------------

CXX      := g++
TARGET   := matmul
SRC      := matmul.cpp

# --- Standard & common flags -----------------------------------------------
STD      := -std=c++20
WARN     := -Wall -Wextra -Wpedantic \
            -Wshadow -Wconversion -Wsign-conversion \
            -Wnull-dereference -Wdouble-promotion
COMMON   := $(STD) $(WARN)

# --- Release flags ----------------------------------------------------------
# -O3          full optimisation
# -march=native auto-vectorise for the host CPU (AVX2/AVX-512 if available)
# -funroll-loops helps the inner matmul loop
# -ffast-math  reassociative FP (safe for benchmarking; remove if bit-exact)
# -DNDEBUG     disable assert() overhead
OPT      := -O3 -march=native -funroll-loops -ffast-math -DNDEBUG

# --- Debug / sanitiser flags ------------------------------------------------
DBG      := -O1 -g3 -fno-omit-frame-pointer \
            -fsanitize=address,undefined

# --- Reference flags --------------------------------------------------------
# Plain -O3 only — no -march=native, no -funroll-loops, no -ffast-math.
# Intentionally conservative so the number is reproducible across machines
# and represents the untuned serial baseline.
REF      := -O3 -DNDEBUG

# The matrix size used for the reference run — large enough to be meaningful,
# small enough to finish quickly. Do not change once baseline is recorded.
REF_N    := 1024

# --- Linker flags -----------------------------------------------------------
LDFLAGS  :=
# Uncomment below to link OpenMP (for future parallel extension)
# LDFLAGS += -fopenmp

# ---------------------------------------------------------------------------
.PHONY: all debug reference bench test clean

all: $(TARGET)

$(TARGET): $(SRC)
	$(CXX) $(COMMON) $(OPT) $(LDFLAGS) $< -o $@
	@echo "Built release binary: $@"

debug: $(SRC)
	$(CXX) $(COMMON) $(DBG) $(LDFLAGS) $< -o $(TARGET)_debug
	@echo "Built debug binary:   $(TARGET)_debug"

# ---------------------------------------------------------------------------
# Reference baseline: plain -O3, always rebuilds, fixed matrix size.
# Run once on a clean clone and record the GFLOP/s number as the baseline
# before any optimisation or code transformation work begins.
# ---------------------------------------------------------------------------
reference: $(SRC)
	@echo ""
	@echo "=== Reference baseline (plain -O3, N=$(REF_N)) ===================="
	$(CXX) $(COMMON) $(REF) $(LDFLAGS) $< -o $(TARGET)_ref
	@echo ""
	./$(TARGET)_ref $(REF_N)
	@echo ""
	@echo "=== Record the GFLOP/s above as your baseline ======================"
	@echo ""

# ---------------------------------------------------------------------------
# Quick benchmark: multiply N×N for a range of sizes
# ---------------------------------------------------------------------------
BENCH_SIZES := 128 256 512 1024

bench: all
	@echo ""
	@echo "=== Benchmark sweep ================================================"
	@for n in $(BENCH_SIZES); do \
	    echo ""; \
	    echo "--- N = $$n ---"; \
	    ./$(TARGET) $$n; \
	done
	@echo ""
	@echo "=== Done ============================================================"

# ---------------------------------------------------------------------------
# Self-test: exercise the corruption-detection path
# ---------------------------------------------------------------------------
test: all
	@echo ""
	@./$(TARGET) 256 && echo "Self-test PASSED" || (echo "Self-test FAILED"; exit 1)

# ---------------------------------------------------------------------------
clean:
	$(RM) $(TARGET) $(TARGET)_debug $(TARGET)_ref
	@echo "Cleaned."
