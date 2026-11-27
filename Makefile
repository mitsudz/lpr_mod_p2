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
#   make clean

CXX      ?= c++
STD      := -std=c++20
WARN     := -Wall -Wextra -Wpedantic -Wshadow
CXXFLAGS ?= -O2 -g
LDFLAGS  += -pthread
INCLUDES := -Isrc -Itests/core

BUILD    := build
TESTS    := test_primes test_dyadic test_modified_sieve test_dfs test_scheduler test_checkpoint test_partition test_endpoint test_distributed
HP_TESTS := test_criterion test_policy test_verify test_hp_distributed
ALL_TESTS := $(TESTS) $(HP_TESTS)
THREADED := test_dfs test_scheduler test_checkpoint test_endpoint test_distributed
CORE_HEADERS := $(shell find src/core -name '*.hpp')
HP_HEADERS := $(shell find src/hp -name '*.hpp')
TEST_HEADERS := $(wildcard tests/core/*.hpp) $(wildcard tests/hp/*.inc)

.PHONY: all hp test test-asan test-tsan test-hp-checkpoint core-standalone clean

all: test

# ---- Normal build ----
$(BUILD)/release/%: tests/core/%.cpp $(CORE_HEADERS) $(TEST_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) $(WARN) $(CXXFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD)/release/%: tests/hp/%.cpp $(CORE_HEADERS) $(HP_HEADERS) $(TEST_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) $(WARN) $(CXXFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

test: $(addprefix $(BUILD)/release/,$(ALL_TESTS))
	@for t in $(ALL_TESTS); do $(BUILD)/release/$$t || exit 1; done

# ---- Sanitizers ----
$(BUILD)/asan/%: tests/core/%.cpp $(CORE_HEADERS) $(TEST_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) $(WARN) -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined $(INCLUDES) $< -o $@ $(LDFLAGS)

$(BUILD)/asan/%: tests/hp/%.cpp $(CORE_HEADERS) $(HP_HEADERS) $(TEST_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) $(WARN) -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined $(INCLUDES) $< -o $@ $(LDFLAGS)

test-asan: $(addprefix $(BUILD)/asan/,$(ALL_TESTS))
	@for t in $(ALL_TESTS); do $(BUILD)/asan/$$t || exit 1; done

$(BUILD)/tsan/%: tests/core/%.cpp $(CORE_HEADERS) $(TEST_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) $(WARN) -O1 -g -fsanitize=thread $(INCLUDES) $< -o $@ $(LDFLAGS)

test-tsan: $(addprefix $(BUILD)/tsan/,$(THREADED))
	@for t in $(THREADED); do $(BUILD)/tsan/$$t || exit 1; done

# ---- Movability of src/core ----
core-standalone:
	@rm -rf $(BUILD)/standalone && mkdir -p $(BUILD)/standalone
	@cp -R src/core $(BUILD)/standalone/core
	@echo "Checking that src/core includes only the standard library and itself"
	@! grep -rnE '#include *<(gmp|gmpxx|mpfr|mpi|omp|boost)' src/core || (echo "non-standard include in src/core" && exit 1)
	@echo "Compiling every core header on its own, from a copy, without include paths"
	@cd $(BUILD)/standalone && for h in $$(find core -name '*.hpp'); do \
		printf '#include "%s"\nint main() {}\n' "$$h" > one.cpp; \
		$(CXX) $(STD) $(WARN) -fsyntax-only one.cpp || { echo "FAILED: $$h"; exit 1; }; \
	done
	@echo "Building test_dfs against the copy"
	$(CXX) $(STD) $(WARN) $(CXXFLAGS) -I$(BUILD)/standalone -Itests/core tests/core/test_dfs.cpp -o $(BUILD)/standalone/test_dfs $(LDFLAGS)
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
	$(CXX) $(STD) $(WARN) $(HP_FLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

# Interrupt / resume chains of the real binary (tests/hp/checkpoint_chain.sh)
test-hp-checkpoint: $(BUILD)/release/hp
	@tests/hp/checkpoint_chain.sh $(BUILD)/release/hp

clean:
	rm -rf $(BUILD)
