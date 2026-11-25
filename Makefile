# Build and test the reusable core (src/core) and, later, the h(p) search.
#
#   make test             build and run the core tests (optimised, asserts on)
#   make test-asan        the same under AddressSanitizer + UBSan
#   make test-tsan        the threaded tests under ThreadSanitizer
#   make core-standalone  check src/core moves cleanly: every header compiles on
#                         its own from a copy outside the project, with no
#                         include paths, and a test builds against the copy
#   make clean

CXX      ?= c++
STD      := -std=c++20
WARN     := -Wall -Wextra -Wpedantic -Wshadow
CXXFLAGS ?= -O2 -g
LDFLAGS  += -pthread
INCLUDES := -Isrc -Itests/core

BUILD    := build
TESTS    := test_primes test_dfs test_scheduler test_modified_sieve
THREADED := test_dfs test_scheduler
CORE_HEADERS := $(shell find src/core -name '*.hpp')
TEST_HEADERS := $(wildcard tests/core/*.hpp)

.PHONY: all test test-asan test-tsan core-standalone clean

all: test

# ---- Normal build ----
$(BUILD)/release/%: tests/core/%.cpp $(CORE_HEADERS) $(TEST_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) $(WARN) $(CXXFLAGS) $(INCLUDES) $< -o $@ $(LDFLAGS)

test: $(addprefix $(BUILD)/release/,$(TESTS))
	@for t in $(TESTS); do $(BUILD)/release/$$t || exit 1; done

# ---- Sanitizers ----
$(BUILD)/asan/%: tests/core/%.cpp $(CORE_HEADERS) $(TEST_HEADERS)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) $(WARN) -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined $(INCLUDES) $< -o $@ $(LDFLAGS)

test-asan: $(addprefix $(BUILD)/asan/,$(TESTS))
	@for t in $(TESTS); do $(BUILD)/asan/$$t || exit 1; done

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

clean:
	rm -rf $(BUILD)
