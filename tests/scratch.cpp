#include "scratch.h"

// The run's scratch folder is taken away when the run ends, so a machine
// does not gather one per run.

#include <system_error>

#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

namespace {

class ScratchCleaner : public Catch::EventListenerBase {
public:
    using Catch::EventListenerBase::EventListenerBase;

    void testRunEnded(const Catch::TestRunStats&) override {
        std::error_code ignored;
        std::filesystem::remove_all(geolabeller::testing::scratch_root(),
                                    ignored);
    }
};

}  // namespace

CATCH_REGISTER_LISTENER(ScratchCleaner)
