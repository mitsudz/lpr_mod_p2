/**
 * modified_sieve.hpp: the arithmetic side of the modified prime sieve
 * (Bagger and Punch, arXiv:2507.21515, Theorem 1).
 *
 * For a support rad(N) = k * p_1...p_{s1} * l_1...l_{s2} (kernel k, sieving
 * primes p_i, large primes l_j):
 *
 *   rho = phi(k)/k,  W = 2^omega(k),  delta = 1 - sum 1/p_i,  eps = sum 1/l_j,
 *   D = delta*rho - eps,
 *   N = rho*W*(s1 + 2*delta - 1) + s2 - delta*rho - eps,
 *
 * and the sieve gives N(e-free elements of A) >= D*|A| - N*K, so if D > 0 and
 * |A| > (N/D) K then A contains a primitive element. A problem combines D and
 * N with its own analytic side (|A| and K); that part is not in the core.
 *
 * Splits are positional: the kernel is the smallest primes, the large primes
 * the largest, the sieving primes in between. A split is identified by its
 * shape (kernel size, number of large primes). For a fixed shape with s1 >= 1,
 * N/D is monotone under domination (making any prime larger never increases
 * it), which is what licenses pruning by minimal completions.
 *
 * EVERY admissible split (s1 >= 1, D > 0) gives a valid criterion, so choosing
 * a split is only an optimisation: a poor choice prunes less, never wrongly.
 * The choice is configurable (SplitStrategy):
 *  - Fixed:  one given shape (e.g. Chen's kernel of 2-3 primes, no large primes);
 *  - Window: every shape with kernel size and large count in given ranges;
 *  - Local:  hill-climbing from a start shape (e.g. the parent node's choice),
 *            moving one step in kernel size and/or large count while it improves.
 *            It may stop at a local optimum: that costs pruning strength only.
 * The usual pattern: choose the shape with a cheap number type (double), then
 * evaluate only that shape with a certified type (Dyadic) to take a decision.
 *
 * The number type T is a template parameter (SieveNumber): double for fast
 * screening, Dyadic (arithmetic_kernel/dyadic.hpp) for certified decisions.
 * With Dyadic, "D > 0" means certainly positive.
 *
 * Unknown primes: a node may know only that p - 1 has `count` further prime
 * factors, each > `lower_bound`. They are put in the large set: s2 grows by
 * the count and eps by at most count / lower_bound (an upper bound, which can
 * only increase N/D, so it is safe).
 **/

#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace dfscore {

// What the sieve arithmetic needs from a number type. For interval types, a < b
// must mean "certainly less".
template <class T>
concept SieveNumber = std::copyable<T> && requires(const T& a, const T& b, std::uint64_t n) {
    T(n);
    { a + b } -> std::convertible_to<T>;
    { a - b } -> std::convertible_to<T>;
    { a * b } -> std::convertible_to<T>;
    { a / b } -> std::convertible_to<T>;
    { a < b } -> std::convertible_to<bool>;
};

// A positional split: the kernel is the kernel_size smallest primes, the large
// set the large_count largest, the sieving primes all others
struct SplitShape {
    std::size_t kernel_size = 0;
    std::size_t large_count = 0;
    bool operator==(const SplitShape&) const = default;
};

// Ranges of shapes (inclusive). large_count ranges over known primes only.
struct SplitWindow {
    std::size_t kernel_min = 0;
    std::size_t kernel_max = 64;
    std::size_t large_min = 0;
    std::size_t large_max = 64;

    bool contains(const SplitShape& s) const {
        return kernel_min <= s.kernel_size && s.kernel_size <= kernel_max && large_min <= s.large_count
               && s.large_count <= large_max;
    }
};

// Primes known to divide but not known individually (see the header comment)
struct UnknownLarge {
    std::size_t count = 0;
    std::uint64_t lower_bound = 0; // Each exceeds this; required > 0 if count > 0
};

struct SplitStrategy {
    enum class Mode { Fixed, Window, Local };
    Mode mode = Mode::Window;
    SplitShape shape;       // Fixed: the shape used; Local: the starting shape
    SplitWindow window;     // Window: the shapes tried; Local: the shapes allowed
    std::size_t max_local_steps = 64;

    static SplitStrategy fixed(SplitShape s) { return {Mode::Fixed, s, {}, 0}; }
    static SplitStrategy all_in(SplitWindow w) { return {Mode::Window, {}, w, 0}; }
    static SplitStrategy local(SplitShape start, SplitWindow allowed = {}) { return {Mode::Local, start, allowed, 64}; }
};

template <class T>
struct SplitValues {
    SplitShape shape;
    std::size_t s1 = 0; // Sieving primes
    std::size_t s2 = 0; // Large primes, including unknown ones
    T rho{};
    std::uint64_t W = 1;
    T delta{};
    T eps{};
    T D{};
    T N{};
};

/*
 * Evaluates splits of one support. reset() takes the increasing support primes
 * and does an O(n) pass (prefix products of (q-1)/q, suffix sums of 1/q);
 * evaluate(shape) is then O(1). Reusable across nodes without reallocating.
 */
template <SieveNumber T>
class SplitEvaluator {
public:
    SplitEvaluator() = default;
    explicit SplitEvaluator(std::span<const std::uint64_t> primes, UnknownLarge unknown = {}) { reset(primes, unknown); }

    void reset(std::span<const std::uint64_t> primes, UnknownLarge unknown = {}) {
        const std::size_t n = primes.size();
        const T zero(std::uint64_t{0});
        const T one(std::uint64_t{1});
        size_ = n;
        unknown_count_ = unknown.count;
        suffix_.assign(n + 1, zero);
        for (std::size_t i = n; i-- > 0;) {
            suffix_[i] = suffix_[i + 1] + one / T(primes[i]);
        }
        rho_prefix_.assign(n + 1, one);
        for (std::size_t i = 0; i < n; ++i) {
            const T q(primes[i]);
            rho_prefix_[i + 1] = rho_prefix_[i] * (q - one) / q;
        }
        unknown_eps_ = unknown.count > 0 ? T(static_cast<std::uint64_t>(unknown.count)) / T(unknown.lower_bound) : zero;
    }

    std::size_t size() const { return size_; }

    // The split of this shape, or nullopt if it is not admissible (s1 < 1 or D not > 0)
    std::optional<SplitValues<T>> evaluate(const SplitShape& shape) const {
        const std::size_t n = size_;
        if (shape.kernel_size + shape.large_count >= n) {
            return std::nullopt; // No sieving prime left
        }
        const T zero(std::uint64_t{0});
        const T one(std::uint64_t{1});
        const T two(std::uint64_t{2});
        SplitValues<T> v;
        v.shape = shape;
        v.s1 = n - shape.kernel_size - shape.large_count;
        v.s2 = shape.large_count + unknown_count_;
        v.rho = rho_prefix_[shape.kernel_size];
        v.W = std::uint64_t{1} << shape.kernel_size;
        v.delta = one - (suffix_[shape.kernel_size] - suffix_[n - shape.large_count]);
        v.eps = suffix_[n - shape.large_count] + unknown_eps_;
        v.D = v.delta * v.rho - v.eps;
        if (!(zero < v.D)) {
            return std::nullopt;
        }
        v.N = v.rho * T(v.W) * (T(static_cast<std::uint64_t>(v.s1)) + two * v.delta - one)
              + T(static_cast<std::uint64_t>(v.s2)) - v.delta * v.rho - v.eps;
        return v;
    }

private:
    std::size_t size_ = 0;
    std::size_t unknown_count_ = 0;
    std::vector<T> suffix_;     // suffix_[i] = sum_{j >= i} 1/q_j
    std::vector<T> rho_prefix_; // rho_prefix_[k] = prod_{j < k} (1 - 1/q_j)
    T unknown_eps_{};
};

// The plain threshold N/D of BP Theorem 1: |A| > (N/D) K suffices
template <SieveNumber T>
T sieve_threshold(const SplitValues<T>& v) {
    return v.N / v.D;
}

/*
 * The split chosen by `strategy`, minimising score(split) (any type with <;
 * default N/D) among the shapes the strategy tries. nullopt if none of them is
 * admissible. *evaluations (if given) receives the number of shapes evaluated.
 */
template <SieveNumber T, class Score>
std::optional<SplitValues<T>> choose_split(const SplitEvaluator<T>& evaluator, const SplitStrategy& strategy,
                                           Score&& score, std::size_t* evaluations = nullptr) {
    using ScoreType = decltype(score(std::declval<const SplitValues<T>&>()));
    std::size_t count = 0;
    auto evaluate = [&](const SplitShape& s) {
        ++count;
        return evaluator.evaluate(s);
    };
    std::optional<SplitValues<T>> best;
    std::optional<ScoreType> best_score;
    auto consider = [&](const std::optional<SplitValues<T>>& v) {
        if (!v) return false;
        auto s = score(*v);
        if (!best_score || s < *best_score) {
            best_score = s;
            best = v;
            return true;
        }
        return false;
    };

    const std::size_t n = evaluator.size();
    switch (strategy.mode) {
    case SplitStrategy::Mode::Fixed:
        consider(evaluate(strategy.shape));
        break;
    case SplitStrategy::Mode::Window: {
        const SplitWindow& w = strategy.window;
        for (std::size_t k = w.kernel_min; k <= w.kernel_max && k < n; ++k) {
            for (std::size_t l = w.large_min; l <= w.large_max && k + l < n; ++l) {
                consider(evaluate({k, l}));
            }
        }
        break;
    }
    case SplitStrategy::Mode::Local: {
        const SplitWindow& w = strategy.window;
        SplitShape current = strategy.shape;
        current.kernel_size = std::clamp(current.kernel_size, w.kernel_min, w.kernel_max);
        current.large_count = std::clamp(current.large_count, w.large_min, w.large_max);
        consider(evaluate(current));
        // If the start is not admissible, fall back to the smallest admissible shapes nearby
        if (!best) {
            for (std::size_t k = w.kernel_min; k <= w.kernel_max && k < n && !best; ++k) {
                consider(evaluate({k, w.large_min}));
            }
            if (!best) break;
            current = best->shape;
        }
        for (std::size_t step = 0; step < strategy.max_local_steps; ++step) {
            // One step in either direction, plus moving one prime directly between
            // the kernel and the large set (sizes wrap below 0: rejected by the window)
            const SplitShape neighbours[6] = {
                {current.kernel_size + 1, current.large_count},
                {current.kernel_size - 1, current.large_count},
                {current.kernel_size, current.large_count + 1},
                {current.kernel_size, current.large_count - 1},
                {current.kernel_size + 1, current.large_count - 1},
                {current.kernel_size - 1, current.large_count + 1},
            };
            bool moved = false;
            SplitShape next = current;
            for (const SplitShape& s : neighbours) {
                if (!w.contains(s) || s.kernel_size + s.large_count >= n) continue;
                if (consider(evaluate(s))) {
                    next = s;
                    moved = true;
                }
            }
            if (!moved) break;
            current = next;
        }
        break;
    }
    }
    if (evaluations) *evaluations = count;
    return best;
}

template <SieveNumber T>
std::optional<SplitValues<T>> choose_split(const SplitEvaluator<T>& evaluator, const SplitStrategy& strategy,
                                           std::size_t* evaluations = nullptr) {
    return choose_split(evaluator, strategy, [](const SplitValues<T>& v) { return sieve_threshold(v); }, evaluations);
}

// Calls cb(const SplitValues<T>&) for every admissible split with a shape in `window`
template <SieveNumber T, class Callback>
void for_each_positional_split(std::span<const std::uint64_t> primes, const SplitWindow& window,
                               const UnknownLarge& unknown, Callback&& cb) {
    const SplitEvaluator<T> evaluator(primes, unknown);
    const std::size_t n = primes.size();
    for (std::size_t k = window.kernel_min; k <= window.kernel_max && k < n; ++k) {
        for (std::size_t l = window.large_min; l <= window.large_max && k + l < n; ++l) {
            if (auto v = evaluator.evaluate({k, l})) {
                cb(static_cast<const SplitValues<T>&>(*v));
            }
        }
    }
}

} // namespace dfscore
