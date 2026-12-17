#include "core/python_random.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>
#include <unordered_set>

#ifdef _MSC_VER
#include <intrin.h>
#endif

namespace geolabeller {

// -- Python's Mersenne Twister ------------------------------------------------

namespace {

// The 128-bit product of two 64-bit numbers: the low half, the high half in
// ``high``.
std::uint64_t multiply_128(std::uint64_t a, std::uint64_t b, std::uint64_t& high) {
#ifdef _MSC_VER
    return _umul128(a, b, &high);
#else
    const unsigned __int128 product = static_cast<unsigned __int128>(a) * b;
    high = static_cast<std::uint64_t>(product >> 64);
    return static_cast<std::uint64_t>(product);
#endif
}

constexpr size_t kN = 624;
constexpr size_t kM = 397;
constexpr std::uint32_t kMatrixA = 0x9908b0dfU;
constexpr std::uint32_t kUpperMask = 0x80000000U;
constexpr std::uint32_t kLowerMask = 0x7fffffffU;

void init_genrand(std::array<std::uint32_t, kN>& mt, std::uint32_t s) {
    mt[0] = s;
    for (size_t i = 1; i < kN; ++i) {
        mt[i] = 1812433253U * (mt[i - 1] ^ (mt[i - 1] >> 30)) +
                static_cast<std::uint32_t>(i);
    }
}

}  // namespace

PythonRandom::PythonRandom(std::uint64_t seed) {
    // random_seed(): the seed's absolute value as 32-bit words, least
    // significant first, at least one; then init_by_array.
    std::vector<std::uint32_t> key;
    for (std::uint64_t n = seed; n != 0; n >>= 32) {
        key.push_back(static_cast<std::uint32_t>(n & 0xffffffffU));
    }
    if (key.empty()) key.push_back(0);
    init_genrand(mt_, 19650218U);
    size_t i = 1;
    size_t j = 0;
    for (size_t k = std::max(kN, key.size()); k; --k) {
        mt_[i] = (mt_[i] ^ ((mt_[i - 1] ^ (mt_[i - 1] >> 30)) * 1664525U)) +
                 key[j] + static_cast<std::uint32_t>(j);
        ++i;
        ++j;
        if (i >= kN) {
            mt_[0] = mt_[kN - 1];
            i = 1;
        }
        if (j >= key.size()) j = 0;
    }
    for (size_t k = kN - 1; k; --k) {
        mt_[i] = (mt_[i] ^ ((mt_[i - 1] ^ (mt_[i - 1] >> 30)) * 1566083941U)) -
                 static_cast<std::uint32_t>(i);
        ++i;
        if (i >= kN) {
            mt_[0] = mt_[kN - 1];
            i = 1;
        }
    }
    mt_[0] = 0x80000000U;
    index_ = kN;
}

std::uint32_t PythonRandom::next_u32() {
    static constexpr std::uint32_t mag01[2] = {0x0U, kMatrixA};
    if (index_ >= kN) {
        size_t kk = 0;
        std::uint32_t y = 0;
        for (; kk < kN - kM; ++kk) {
            y = (mt_[kk] & kUpperMask) | (mt_[kk + 1] & kLowerMask);
            mt_[kk] = mt_[kk + kM] ^ (y >> 1) ^ mag01[y & 0x1U];
        }
        for (; kk < kN - 1; ++kk) {
            y = (mt_[kk] & kUpperMask) | (mt_[kk + 1] & kLowerMask);
            mt_[kk] = mt_[kk + kM - kN] ^ (y >> 1) ^ mag01[y & 0x1U];
        }
        y = (mt_[kN - 1] & kUpperMask) | (mt_[0] & kLowerMask);
        mt_[kN - 1] = mt_[kM - 1] ^ (y >> 1) ^ mag01[y & 0x1U];
        index_ = 0;
    }
    std::uint32_t y = mt_[index_++];
    y ^= (y >> 11);
    y ^= (y << 7) & 0x9d2c5680U;
    y ^= (y << 15) & 0xefc60000U;
    y ^= (y >> 18);
    return y;
}

std::uint64_t PythonRandom::getrandbits(int k) {
    if (k < 0 || k > 64) {
        throw std::invalid_argument("PythonRandom::getrandbits: 0..64 bits");
    }
    if (k == 0) return 0;
    if (k <= 32) return next_u32() >> (32 - k);
    // Word by word, least significant first; the last word keeps its
    // top bits.
    const std::uint64_t low = next_u32();
    const int rest = k - 32;
    const std::uint64_t high = next_u32() >> (32 - rest);
    return low | (high << 32);
}

std::uint64_t PythonRandom::randbelow(std::uint64_t n) {
    if (n == 0) throw std::invalid_argument("PythonRandom::randbelow(0)");
    const int k = static_cast<int>(std::bit_width(n));
    std::uint64_t r = getrandbits(k);
    while (r >= n) r = getrandbits(k);
    return r;
}

std::vector<size_t> PythonRandom::sample(size_t n, size_t k) {
    if (k > n) {
        throw std::invalid_argument(
            "Sample larger than population or is negative");
    }
    std::vector<size_t> result(k);
    // Python: setsize = 21, plus 4 ** ceil(log(3k, 4)) for k above 5 -
    // math.log(x, base) being log(x) / log(base).
    double setsize = 21.0;
    if (k > 5) {
        const double power =
            std::ceil(std::log(static_cast<double>(k * 3)) / std::log(4.0));
        setsize += std::pow(4.0, power);
    }
    if (static_cast<double>(n) <= setsize) {
        std::vector<size_t> pool(n);
        for (size_t i = 0; i < n; ++i) pool[i] = i;
        for (size_t i = 0; i < k; ++i) {
            const size_t j = static_cast<size_t>(randbelow(n - i));
            result[i] = pool[j];
            pool[j] = pool[n - i - 1];
        }
    } else {
        std::unordered_set<size_t> selected;
        for (size_t i = 0; i < k; ++i) {
            size_t j = static_cast<size_t>(randbelow(n));
            while (selected.contains(j)) {
                j = static_cast<size_t>(randbelow(n));
            }
            selected.insert(j);
            result[i] = j;
        }
    }
    return result;
}

// -- numpy's PCG64 ------------------------------------------------------------

namespace {

// PCG's 128-bit multiplier, high and low halves.
constexpr std::uint64_t kMultHi = 0x2360ED051FC65DA4ULL;
constexpr std::uint64_t kMultLo = 0x4385DF649FCCF645ULL;

// SeedSequence's constants.
constexpr std::uint32_t kInitA = 0x43b0d7e5U;
constexpr std::uint32_t kMultA = 0x931e8875U;
constexpr std::uint32_t kInitB = 0x8b51f9ddU;
constexpr std::uint32_t kMultB = 0x58f38dedU;
constexpr std::uint32_t kMixMultL = 0xca01f9ddU;
constexpr std::uint32_t kMixMultR = 0x4973f715U;
constexpr int kXShift = 16;
constexpr size_t kPoolSize = 4;

// a * b as 128 bits: (high, low).
std::pair<std::uint64_t, std::uint64_t> multiply(std::uint64_t a,
                                                 std::uint64_t b) {
    const std::uint64_t a_lo = a & 0xffffffffU;
    const std::uint64_t a_hi = a >> 32;
    const std::uint64_t b_lo = b & 0xffffffffU;
    const std::uint64_t b_hi = b >> 32;
    const std::uint64_t lo_lo = a_lo * b_lo;
    const std::uint64_t hi_lo = a_hi * b_lo;
    const std::uint64_t lo_hi = a_lo * b_hi;
    const std::uint64_t hi_hi = a_hi * b_hi;
    const std::uint64_t cross = (lo_lo >> 32) + (hi_lo & 0xffffffffU) + lo_hi;
    const std::uint64_t high = hi_hi + (hi_lo >> 32) + (cross >> 32);
    const std::uint64_t low = (cross << 32) | (lo_lo & 0xffffffffU);
    return {high, low};
}

// (hi, lo) += (b_hi, b_lo), mod 2**128.
void add(std::uint64_t& hi, std::uint64_t& lo, std::uint64_t b_hi,
         std::uint64_t b_lo) {
    const std::uint64_t sum = lo + b_lo;
    hi += b_hi + (sum < lo ? 1 : 0);
    lo = sum;
}

// The seed's entropy mixed into SeedSequence's pool of four words.
std::array<std::uint32_t, kPoolSize> seed_pool(std::uint64_t seed) {
    std::vector<std::uint32_t> entropy;
    for (std::uint64_t n = seed; n != 0; n >>= 32) {
        entropy.push_back(static_cast<std::uint32_t>(n & 0xffffffffU));
    }
    if (entropy.empty()) entropy.push_back(0);
    std::uint32_t hash_const = kInitA;
    const auto hashmix = [&](std::uint32_t value) {
        value ^= hash_const;
        hash_const *= kMultA;
        value *= hash_const;
        value ^= value >> kXShift;
        return value;
    };
    const auto mix = [](std::uint32_t x, std::uint32_t y) {
        std::uint32_t result = kMixMultL * x - kMixMultR * y;
        result ^= result >> kXShift;
        return result;
    };
    std::array<std::uint32_t, kPoolSize> pool{};
    for (size_t i = 0; i < kPoolSize; ++i) {
        pool[i] = hashmix(i < entropy.size() ? entropy[i] : 0U);
    }
    for (size_t src = 0; src < kPoolSize; ++src) {
        for (size_t dst = 0; dst < kPoolSize; ++dst) {
            if (src != dst) pool[dst] = mix(pool[dst], hashmix(pool[src]));
        }
    }
    for (size_t src = kPoolSize; src < entropy.size(); ++src) {
        for (size_t dst = 0; dst < kPoolSize; ++dst) {
            pool[dst] = mix(pool[dst], hashmix(entropy[src]));
        }
    }
    return pool;
}

}  // namespace

NumpyGenerator::NumpyGenerator(std::uint64_t seed) {
    // SeedSequence(seed).generate_state(4, uint64): eight 32-bit words,
    // paired little end first.
    const auto pool = seed_pool(seed);
    std::uint32_t hash_const = kInitB;
    std::array<std::uint64_t, 4> words{};
    for (size_t i = 0; i < 8; ++i) {
        std::uint32_t value = pool[i % kPoolSize];
        value ^= hash_const;
        hash_const *= kMultB;
        value *= hash_const;
        value ^= value >> kXShift;
        if (i % 2 == 0) {
            words[i / 2] = value;
        } else {
            words[i / 2] |= std::uint64_t{value} << 32;
        }
    }
    // pcg64_set_seed: state words[0..1], sequence words[2..3], high first;
    // then pcg_setseq_128_srandom_r.
    const std::uint64_t seq_hi = words[2];
    const std::uint64_t seq_lo = words[3];
    inc_hi_ = (seq_hi << 1) | (seq_lo >> 63);
    inc_lo_ = (seq_lo << 1) | 1U;
    state_hi_ = 0;
    state_lo_ = 0;
    step();
    add(state_hi_, state_lo_, words[0], words[1]);
    step();
}

void NumpyGenerator::step() {
    // state = state * multiplier + increment, mod 2**128.
    auto [hi, lo] = multiply(state_lo_, kMultLo);
    hi += state_hi_ * kMultLo + state_lo_ * kMultHi;
    add(hi, lo, inc_hi_, inc_lo_);
    state_hi_ = hi;
    state_lo_ = lo;
}

std::uint64_t NumpyGenerator::next_u64() {
    step();
    // XSL-RR: the halves xored, rotated right by the top six bits.
    const std::uint64_t xored = state_hi_ ^ state_lo_;
    const int rot = static_cast<int>(state_hi_ >> 58);
    return std::rotr(xored, rot);
}

std::uint32_t NumpyGenerator::next_u32() {
    if (has_u32_) {
        has_u32_ = false;
        return u32_;
    }
    const std::uint64_t next = next_u64();
    has_u32_ = true;
    u32_ = static_cast<std::uint32_t>(next >> 32);
    return static_cast<std::uint32_t>(next & 0xffffffffU);
}

double NumpyGenerator::next_double() {
    return static_cast<double>(next_u64() >> 11) *
           (1.0 / 9007199254740992.0);
}

double NumpyGenerator::uniform(double low, double high) {
    // random_uniform(lower, range): range worked out first, as numpy does.
    const double range = high - low;
    return low + range * next_double();
}

std::uint64_t NumpyGenerator::interval(std::uint64_t max) {
    if (max == 0) return 0;
    std::uint64_t mask = max;
    mask |= mask >> 1;
    mask |= mask >> 2;
    mask |= mask >> 4;
    mask |= mask >> 8;
    mask |= mask >> 16;
    mask |= mask >> 32;
    std::uint64_t value = 0;
    if (max <= 0xffffffffULL) {
        while ((value = (next_u32() & mask)) > max) {
        }
    } else {
        while ((value = (next_u64() & mask)) > max) {
        }
    }
    return value;
}

std::uint64_t NumpyGenerator::bounded(std::uint64_t max) {
    if (max == 0) return 0;
    if (max <= 0xffffffffULL) {
        if (max == 0xffffffffULL) return next_u32();
        // buffered_bounded_lemire_uint32
        const auto excluded = static_cast<std::uint32_t>(max + 1);
        std::uint64_t m = static_cast<std::uint64_t>(next_u32()) * excluded;
        auto leftover = static_cast<std::uint32_t>(m);
        if (leftover < excluded) {
            const std::uint32_t threshold =
                (0xffffffffU - static_cast<std::uint32_t>(max)) % excluded;
            while (leftover < threshold) {
                m = static_cast<std::uint64_t>(next_u32()) * excluded;
                leftover = static_cast<std::uint32_t>(m);
            }
        }
        return m >> 32;
    }
    if (max == 0xffffffffffffffffULL) return next_u64();
    // bounded_lemire_uint64: the 128-bit product's high half.
    const std::uint64_t excluded = max + 1;
    std::uint64_t high = 0;
    std::uint64_t leftover = multiply_128(next_u64(), excluded, high);
    if (leftover < excluded) {
        const std::uint64_t threshold = (0xffffffffffffffffULL - max) % excluded;
        while (leftover < threshold) {
            leftover = multiply_128(next_u64(), excluded, high);
        }
    }
    return high;
}

std::vector<std::int64_t> NumpyGenerator::choice_without_replacement(
    std::int64_t n, std::int64_t size) {
    if (size > n) {
        throw std::invalid_argument(
            "Cannot take a larger sample than population when replace is "
            "False");
    }
    if (size < 0) throw std::invalid_argument("negative dimensions are not allowed");
    // _shuffle_int: positions n-1 down to ``first`` swapped with one at or
    // before them.
    const auto shuffle_from = [this](std::vector<std::int64_t>& data,
                                     std::int64_t count, std::int64_t first) {
        for (std::int64_t i = count - 1; i >= first; --i) {
            const auto j = static_cast<size_t>(bounded(static_cast<std::uint64_t>(i)));
            std::swap(data[static_cast<size_t>(i)], data[j]);
        }
    };
    constexpr std::int64_t kCutoff = 50;
    if (n > 10000 && size > n / kCutoff) {
        std::vector<std::int64_t> all(static_cast<size_t>(n));
        for (std::int64_t i = 0; i < n; ++i) all[static_cast<size_t>(i)] = i;
        shuffle_from(all, n, std::max<std::int64_t>(n - size, 1));
        return std::vector<std::int64_t>(all.end() - size, all.end());
    }
    // Floyd's: for j from n - size up, a number in [0, j], or j itself
    // when that number is taken already.
    std::vector<std::int64_t> picks(static_cast<size_t>(size));
    std::unordered_set<std::int64_t> taken;
    taken.reserve(static_cast<size_t>(size) * 2);
    for (std::int64_t j = n - size; j < n; ++j) {
        const auto value =
            static_cast<std::int64_t>(bounded(static_cast<std::uint64_t>(j)));
        const std::int64_t pick = taken.insert(value).second ? value : j;
        if (pick == j) taken.insert(j);
        picks[static_cast<size_t>(j - n + size)] = pick;
    }
    shuffle_from(picks, size, 1);
    return picks;
}

}  // namespace geolabeller
