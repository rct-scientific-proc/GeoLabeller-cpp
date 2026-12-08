#pragma once

// What the parts of a frame cost, for --timing: a large project measured
// by a script. Off, a Scope is one test of a flag.

#include <cstdio>

namespace geolabeller::app::timing {

void enable();
bool enabled();

// The seconds one named part took, added to its total.
void add(const char* part, double seconds);

// The mean of each part over `frames` frames, in milliseconds, on one
// line; the totals start again.
void report(std::FILE* out, int frames);

// A part of the frame: from here to the end of the block.
class Scope {
public:
    explicit Scope(const char* part);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    const char* part_;
    double started_ = 0.0;
};

}  // namespace geolabeller::app::timing
