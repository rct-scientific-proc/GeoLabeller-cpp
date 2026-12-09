#pragma once

// numpy's sum of a contiguous run of numbers, in its own order (its
// pairwise_sum): under 8 numbers one after another from zero; up to 128 in
// eight running sums, combined ((0+1)+(2+3))+((4+5)+(6+7)), then the rest
// one by one; more split in halves (each a whole number of eights). The
// same type throughout, as numpy keeps a float32 sum in 32 bits. Checked
// against numpy (2026-12-09): a sum of 9 numbers differs from one taken
// left to right in about a third of cases.

#include <cstddef>

namespace geolabeller::learn {

template <typename T>
T numpy_sum(const T* a, size_t n) {
    if (n < 8) {
        T result = T(0);
        for (size_t i = 0; i < n; ++i) result += a[i];
        return result;
    }
    if (n <= 128) {
        T r[8];
        for (size_t j = 0; j < 8; ++j) r[j] = a[j];
        size_t i = 8;
        for (; i < n - (n % 8); i += 8) {
            for (size_t j = 0; j < 8; ++j) r[j] += a[i + j];
        }
        T result = ((r[0] + r[1]) + (r[2] + r[3])) +
                   ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i) result += a[i];
        return result;
    }
    size_t half = n / 2;
    half -= half % 8;
    return numpy_sum(a, half) + numpy_sum(a + half, n - half);
}

}  // namespace geolabeller::learn
