# Build and test the reusable core (src/core) and the h(p) search (src/hp).
#
#   make test             build and run the core and hp tests (optimised, asserts on)
#   make test-asan        the same under AddressSanitizer + UBSan
#   make test-tsan        the threaded tests under ThreadSanitizer
#   make core-standalone  check src/core moves cleanly: every header compiles on
#                         its own from a copy outside the project, with no
#                         include paths, and a test builds against the copy
#   make hp               build the search binary build/release/hp (-O3, no asserts)
#   make test-hp-checkpoint  interrupt / resume chains of the hp binary
#   make hp-mpi           build build/release/hp_mpi (hp with --mpi; needs mpicxx)
#   make test-mpi         the MPI transport and distributed tests under mpirun
#   make clean

CXX      ?= c++
STD      := -std=c++20
# No fused multiply-adds: doubles steer the search (which points are certified),
# so they must round identically on every machine (core/arithmetic_kernel/det_math.hpp).
FP       := -ffp-contract=off
WARN     := -Wall -Wextra -Wpedantic -Wshadow
CXXFLAGS ?= -O2 -g
LDFLAGS  += -pthread
MPICXX   ?= mpicxx
MPIRUN   ?= mpirun
MPI_RANKS ?= 2 3 4
INCLUDES := -Isrc -Itests/core

BUILD    := build
TESTS    := test_det_math test_primes test_dyadic test_modified_sieve test_dfs test_scheduler test_checkpoint test_partition test_endpoint test_distributed
HP_TESTS := test_criterion test_policy test_verify test_hp_distributed
ALL_TESTS := $(TESTS) $(HP_TESTS)
THREADED := test_dfs test_scheduler test_checkpoint test_endpoint test_distributed
CORE_HEADERS := $(shell find src/core -name '*.hpp')
HP_HEADERS := $(shell find src/hp -name '*.hpp')
TEST_HEADERS := $(wildcard tests/core/*.hpp) $(wildcard tests/core/*.inc) $(wildcard tests/hp/*.inc)

.PHONY: all hp hp-mpi test-mpi check-screening-math test test-asan test-tsan test-hp-checkpoint core-standalone clean

all: test

# ---- Normal build ----
$(BUILD)/release/%: tests/core/%.cpp $(CORE_HEADERS) $(TEST_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) $(FP) $(WARN) $(CXXFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD)/release/%: tests/hp/%.cpp $(CORE_HEADERS) $(HP_HEADERS) $(TEST_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) $(FP) $(WARN) $(CXXFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

test: $(addprefix $(BUILD)/release/,$(ALL_TESTS)) check-screening-math
	@for t in $(ALL_TESTS); do $(BUILD)/release/$$t || exit 1; done

# The search's doubles must come from det_math, never the C library's log/exp/pow
check-screening-math:
	@! grep -nE 'std::(log|log2|log10|log1p|exp|exp2|expm1|pow|cbrt|fma)\(' src/hp/*.hpp src/core/*.hpp \
		src/core/distribution_kernel/*.hpp src/core/parallelism_kernel/*.hpp \
		|| (echo "C library math in the search path: use core/arithmetic_kernel/det_math.hpp" && exit 1)
	@! grep -nE 'std::(log|exp|pow|fma)[a-z0-9]*\(' src/core/arithmetic_kernel/det_math.hpp \
		|| (echo "det_math.hpp must not call the C library's log/exp/pow" && exit 1)

# ---- Sanitizers ----
$(BUILD)/asan/%: tests/core/%.cpp $(CORE_HEADERS) $(TEST_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) $(FP) $(WARN) -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD)/asan/%: tests/hp/%.cpp $(CORE_HEADERS) $(HP_HEADERS) $(TEST_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) $(FP) $(WARN) -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined $(INCLUDES) $< -o $@ $(LDFLAGS)

test-asan: $(addprefix $(BUILD)/asan/,$(ALL_TESTS))
	@for t in $(ALL_TESTS); do $(BUILD)/asan/$$t || exit 1; done

$(BUILD)/tsan/%: tests/core/%.cpp $(CORE_HEADERS) $(TEST_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) $(FP) $(WARN) -O1 -g -fsanitize=thread $(INCLUDES) $< -o $@ $(LDFLAGS)

test-tsan: $(addprefix $(BUILD)/tsan/,$(THREADED))
	@for t in $(THREADED); do $(BUILD)/tsan/$$t || exit 1; done

# ---- Movability of src/core ----
core-standalone:
	@rm -rf $(BUILD)/standalone && mkdir -p $(BUILD)/standalone
	@cp -R src/core $(BUILD)/standalone/core
	@echo "Checking that src/core includes only the standard library and itself"
	@! grep -rnE '#include *<(gmp|gmpxx|mpfr|mpi|omp|boost)' src/core --exclude-dir=mpi_kernel || (echo "non-standard include in src/core" && exit 1)
	@echo "Compiling every core header on its own, from a copy, without include paths"
	@cd $(BUILD)/standalone && for h in $$(find core -name '*.hpp' -not -path 'core/mpi_kernel/*'); do \
		printf '#include "%s"\nint main() {}\n' "$$h" > one.cpp; \
		$(CXX) $(STD) $(FP) $(WARN) -fsyntax-only one.cpp || { echo "FAILED: $$h"; exit 1; }; \
	done
	@if command -v $(MPICXX) > /dev/null; then \
		echo "Compiling core/mpi_kernel (the only part allowed <mpi.h>) with $(MPICXX)"; \
		cd $(BUILD)/standalone && for h in $$(find core/mpi_kernel -name '*.hpp'); do \
			printf '#include "%s"\nint main() {}\n' "$$h" > one.cpp; \
			$(MPICXX) $(STD) $(FP) $(WARN) -fsyntax-only one.cpp || { echo "FAILED: $$h"; exit 1; }; \
		done; \
	else echo "($(MPICXX) not found: core/mpi_kernel not compiled)"; fi
	@echo "Building test_dfs against the copy"
	$(CXX) $(STD) $(FP) $(WARN) $(CXXFLAGS) -I$(BUILD)/standalone -Itests/core tests/core/test_dfs.cpp -o $(BUILD)/standalone/test_dfs $(LDFLAGS)
	@$(BUILD)/standalone/test_dfs

# ---- The h(p) binary ----
# The build commit (with "-dirty" for uncommitted changes) goes into every
# checkpoint's fingerprint, so a checkpoint is only resumed by the same code.
# HP_COMMIT (environment or make argument) overrides it, for builds from an
# exported tree without .git (scripts/slurm/hp.slurm). EXTRA_CXXFLAGS (e.g.
# -march=native) is added to the hp build.
ifdef HP_COMMIT
COMMIT := $(HP_COMMIT)
else
COMMIT := $(shell git rev-parse --short=12 HEAD 2>/dev/null || echo unknown)$(shell test -z "$$(git status --porcelain -- src 2>/dev/null)" || echo -dirty)
endif
HP_FLAGS := -O3 -DNDEBUG -DHP_COMMIT='"$(COMMIT)"' $(EXTRA_CXXFLAGS)

hp: $(BUILD)/release/hp

# Rebuilt whenever the commit changes (the stamp file records it)
$(BUILD)/commit.$(COMMIT):
	@mkdir -p $(BUILD)
	@rm -f $(BUILD)/commit.*
	@touch $@

$(BUILD)/release/hp: src/hp/main.cpp $(CORE_HEADERS) $(HP_HEADERS) $(BUILD)/commit.$(COMMIT)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) $(FP) $(WARN) $(HP_FLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

# hp with --mpi (multi-node runs over core/mpi_kernel); otherwise the same as hp
hp-mpi: $(BUILD)/release/hp_mpi

$(BUILD)/release/hp_mpi: src/hp/main.cpp $(CORE_HEADERS) $(HP_HEADERS) $(BUILD)/commit.$(COMMIT)
	@mkdir -p $(dir $@)
	$(MPICXX) $(STD) $(FP) $(WARN) $(HP_FLAGS) -DHP_MPI $(INCLUDES) $< -o $@ $(LDFLAGS)

# ---- MPI tests (tests/mpi), each under mpirun for every rank count in MPI_RANKS ----
MPI_TESTS := test_mpi_transport test_mpi_distributed

$(BUILD)/mpi/%: tests/mpi/%.cpp $(CORE_HEADERS) $(HP_HEADERS) $(TEST_HEADERS)
	@mkdir -p $(dir $@)
	$(MPICXX) $(STD) $(FP) $(WARN) $(CXXFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

test-mpi: $(addprefix $(BUILD)/mpi/,$(MPI_TESTS)) $(BUILD)/release/hp $(BUILD)/release/hp_mpi
	@for t in $(MPI_TESTS); do for n in $(MPI_RANKS); do \
		echo "$$t, $$n ranks"; \
		$(MPIRUN) -np $$n --oversubscribe $(BUILD)/mpi/$$t || exit 1; \
	done; done
	@MPIRUN=$(MPIRUN) tests/mpi/checkpoint_chain_mpi.sh $(BUILD)/release/hp $(BUILD)/release/hp_mpi

# Interrupt / resume chains of the real binary (tests/hp/checkpoint_chain.sh)
test-hp-checkpoint: $(BUILD)/release/hp
	@tests/hp/checkpoint_chain.sh $(BUILD)/release/hp

clean:
	rm -rf $(BUILD)
