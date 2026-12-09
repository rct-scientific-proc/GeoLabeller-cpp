#pragma once

// The two random streams the Python app's learning draws from, number for
// number, so the C++ draws the same examples and holds out the same chips:
//
// - PythonRandom: Python's random.Random(seed), the Mersenne Twister as
//   random.seed(int) seeds it, and the sample() that gather_examples
//   draws the project's labels with;
// - NumpyGenerator: numpy's default_rng(seed), PCG64 seeded through
//   SeedSequence, the shuffle() the learner's hold-out is made with, and
//   the uniform() Find Objects draws its background places with.
//
// Checked against Python and numpy by tests/oracle/
// make_learn_rules_fixtures.py (random.json), and uniform() by
// make_detection_update_fixtures.py.

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace geolabeller {

class PythonRandom {
public:
    // random.Random(seed) for a whole number seed of at most 64 bits.
    explicit PythonRandom(std::uint64_t seed);

    // getrandbits(32).
    std::uint32_t next_u32();
    // getrandbits(k) for 0 <= k <= 64.
    std::uint64_t getrandbits(int k);
    // _randbelow(n): a whole number in [0, n), for n above zero.
    std::uint64_t randbelow(std::uint64_t n);
    // sample(range(n), k): k distinct positions of 0..n-1, in the order
    // drawn. Both of Python's ways: a pool for a small population, a set
    // of those taken for a large one. k must be at most n.
    std::vector<size_t> sample(size_t n, size_t k);

private:
    std::array<std::uint32_t, 624> mt_{};
    size_t index_ = 624;
};

class NumpyGenerator {
public:
    // numpy.random.default_rng(seed) for a whole number seed of at most
    // 64 bits.
    explicit NumpyGenerator(std::uint64_t seed);

    // The 128-bit state and increment, high half first (for the tests).
    std::pair<std::uint64_t, std::uint64_t> state() const {
        return {state_hi_, state_lo_};
    }
    std::pair<std::uint64_t, std::uint64_t> increment() const {
        return {inc_hi_, inc_lo_};
    }

    // bit_generator.random_raw(): the next 64 bits.
    std::uint64_t next_u64();
    // The next 32 bits: the low half of a fresh 64, then its high half.
    std::uint32_t next_u32();
    // random(): a double in [0, 1).
    double next_double();
    // uniform(low, high): low + (high - low) * random(), one draw even when
    // high equals low. An array's uniform(low, high, n) is n of these in
    // turn. (numpy raises OverflowError for an infinite range; this does
    // not look.)
    double uniform(double low, double high);
    // random_interval: a whole number in [0, max], by masked rejection.
    std::uint64_t interval(std::uint64_t max);

    // shuffle() of a one-dimensional array: Fisher-Yates from the end.
    template <class T>
    void shuffle(std::vector<T>& items) {
        for (size_t i = items.size(); i-- > 1;) {
            const size_t j = static_cast<size_t>(interval(i));
            std::swap(items[i], items[j]);
        }
    }

    // random_bounded_uint64(0, max) without the mask: a whole number in
    // [0, max] by Lemire's multiply-and-reject - on 32 bits (next_u32)
    // up to 0xffffffff, on 64 above - and no draw at all for 0. What
    // integers() and choice() draw with.
    std::uint64_t bounded(std::uint64_t max);

    // choice(n, size, replace=False): ``size`` different positions of
    // 0..n-1, in the order numpy gives them. Its two ways: for n over
    // 10,000 and size over n // 50, the last ``size`` of 0..n-1 shuffled
    // from the end down to n - size; else Floyd's algorithm, then the
    // picks shuffled. std::invalid_argument for a size above n or below
    // zero, as numpy raises ValueError.
    std::vector<std::int64_t> choice_without_replacement(std::int64_t n,
                                                         std::int64_t size);

private:
    void step();

    std::uint64_t state_hi_ = 0;
    std::uint64_t state_lo_ = 0;
    std::uint64_t inc_hi_ = 0;
    std::uint64_t inc_lo_ = 0;
    bool has_u32_ = false;
    std::uint32_t u32_ = 0;
};

}  // namespace geolabeller
