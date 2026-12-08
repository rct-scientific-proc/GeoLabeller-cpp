#include "app/timing.h"

#include <chrono>
#include <cstring>
#include <utility>
#include <vector>

namespace geolabeller::app::timing {

namespace {

bool g_enabled = false;
// In the order first met: a frame's parts, a dozen at most.
std::vector<std::pair<const char*, double>> g_parts;

double now() {
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch())
        .count();
}

}  // namespace

void enable() { g_enabled = true; }
bool enabled() { return g_enabled; }

void add(const char* part, double seconds) {
    for (auto& [name, total] : g_parts) {
        if (std::strcmp(name, part) == 0) {
            total += seconds;
            return;
        }
    }
    g_parts.emplace_back(part, seconds);
}

void report(std::FILE* out, int frames) {
    if (frames > 0 && !g_parts.empty()) {
        std::fprintf(out, "   ");
        for (const auto& [name, total] : g_parts) {
            std::fprintf(out, " %s %.2f", name, total * 1000.0 / frames);
        }
        std::fprintf(out, "\n");
    }
    g_parts.clear();
}

Scope::Scope(const char* part) : part_(part) {
    if (g_enabled) started_ = now();
}

Scope::~Scope() {
    if (g_enabled) add(part_, now() - started_);
}

}  // namespace geolabeller::app::timing
