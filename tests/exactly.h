#pragma once

// A number compared to the last bit. The ports of the Python app's logic
// promise Python's own digits - a distance decides which label is nearest
// and which pair is listed first - so "close" is not the test: 0.0 and
// -0.0 are two numbers here, and so are neighbours one step apart.

#include <bit>
#include <cstdint>
#include <cstdio>
#include <string>

#include <catch2/matchers/catch_matchers.hpp>

namespace geolabeller::testing {

class IsExactly final : public Catch::Matchers::MatcherBase<double> {
public:
    explicit IsExactly(double expected) : expected_(expected) {}

    bool match(const double& actual) const override {
        return std::bit_cast<std::uint64_t>(actual) ==
               std::bit_cast<std::uint64_t>(expected_);
    }

    std::string describe() const override {
        char text[64];
        std::snprintf(text, sizeof text, "is exactly %.17g", expected_);
        return text;
    }

private:
    double expected_;
};

}  // namespace geolabeller::testing
