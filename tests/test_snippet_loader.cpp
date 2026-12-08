// The snippet loader: the Python app's SnippetLoader (app/snippets.py) and
// what its tests ask of it (tests/test_snippet_loader_many.py,
// test_audit_loader_races.py, test_scale_paths.py): newest request wins,
// a cache by bytes and by what a picture shows, reads grouped by image,
// earlier chips first, cancelling, shutting down.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "fixture_values.h"
#include "raster/snippet_loader.h"
#include "raster_fixture.h"

using namespace geolabeller;
using namespace geolabeller::raster;
using namespace geolabeller::testing;

namespace {

// A picture that says where it was read: its width is the x asked for,
// its height the y, its one byte the reader's mark.
RgbImage marked(double x, double y, std::uint8_t mark = 7) {
    RgbImage out;
    out.width = static_cast<int>(x);
    out.height = static_cast<int>(y);
    out.rgb.assign(static_cast<size_t>(out.width) * out.height * 3, mark);
    return out;
}

// Holds every read until opened.
class Gate {
public:
    void wait() {
        std::unique_lock hold(lock_);
        ++waiting_;
        changed_.notify_all();
        changed_.wait(hold, [this] { return open_; });
        --waiting_;
    }
    void open() {
        std::lock_guard hold(lock_);
        open_ = true;
        changed_.notify_all();
    }
    // Until a read is held at the gate.
    void until_held() {
        std::unique_lock hold(lock_);
        changed_.wait(hold, [this] { return waiting_ > 0; });
    }

private:
    std::mutex lock_;
    std::condition_variable changed_;
    bool open_ = false;
    int waiting_ = 0;
};

// What the readers were asked, in order.
struct Log {
    std::mutex lock;
    std::vector<std::string> reads;
    void add(std::string what) {
        std::lock_guard hold(lock);
        reads.push_back(std::move(what));
    }
    std::vector<std::string> taken() {
        std::lock_guard hold(lock);
        return reads;
    }
};

// Everything that arrives until the loader has nothing left to do.
std::vector<SnippetDelivery> settle(SnippetLoader& loader) {
    std::vector<SnippetDelivery> all;
    const auto give_up =
        std::chrono::steady_clock::now() + std::chrono::seconds(20);
    for (;;) {
        for (auto& delivery : loader.take_ready()) all.push_back(delivery);
        if (loader.idle()) {
            for (auto& delivery : loader.take_ready()) all.push_back(delivery);
            return all;
        }
        REQUIRE(std::chrono::steady_clock::now() < give_up);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

const DisplaySettings kPlain{};

}  // namespace

TEST_CASE("A snippet read on a worker is the one read directly",
          "[snippet_loader]") {
    const Json cases = json_file(std::string(GEOLABELLER_FIXTURES) +
                                 "/snippet_read/cases.json");
    const std::string folder = work_folder("snippet_loader/src");
    const std::string path = write_image(cases["images"][0]["recipe"], folder);

    SnippetLoader loader(2);
    loader.request(1, path, 40.0, 30.0, 32, kPlain);
    loader.request(2, path, 119.0, 99.0, 32, kPlain);
    loader.request(3, folder + "/no such file.tif", 10.0, 10.0, 32, kPlain);
    const auto got = settle(loader);
    REQUIRE(got.size() == 3);
    for (const SnippetDelivery& delivery : got) {
        INFO("key " << delivery.key);
        if (delivery.key == 3) {
            CHECK_FALSE(delivery.picture);
            continue;
        }
        RgbImage direct;
        const double x = delivery.key == 1 ? 40.0 : 119.0;
        const double y = delivery.key == 1 ? 30.0 : 99.0;
        std::string error;
        const ReadResult read =
            read_label_snippet(path, x, y, 32, kPlain, direct, &error);
        INFO(error);
        REQUIRE(read == ReadResult::Drawn);
        REQUIRE(delivery.picture);
        CHECK(*delivery.picture == direct);
    }

    // Many of one file, opened once: the same pictures, whatever the order
    // of the centres; a chip outside the image has none.
    const std::vector<std::pair<double, double>> centres = {
        {100.0, 90.0}, {5.0, 5.0}, {60.0, 5.0}, {-500.0, -500.0}, {5.0, 90.0}};
    const auto many = read_label_snippets(path, centres, 24, kPlain);
    REQUIRE(many.size() == centres.size());
    for (size_t i = 0; i < centres.size(); ++i) {
        INFO("centre " << i);
        RgbImage direct;
        const ReadResult one = read_label_snippet(
            path, centres[i].first, centres[i].second, 24, kPlain, direct);
        CHECK(many[i].has_value() == (one == ReadResult::Drawn));
        if (many[i]) CHECK(*many[i] == direct);
    }
    CHECK_FALSE(read_label_snippets(path, {}, 24, kPlain).size());
    const auto unreadable =
        read_label_snippets(folder + "/nothing.tif", centres, 24, kPlain);
    REQUIRE(unreadable.size() == centres.size());
    for (const auto& one : unreadable) CHECK_FALSE(one);
}

TEST_CASE("The cache serves at once, knows the settings and the salt",
          "[snippet_loader]") {
    std::atomic<int> reads = 0;
    SnippetLoader loader(
        2, [&](const std::string&, double x, double y, int, const DisplaySettings&) {
            ++reads;
            return std::optional(marked(x, y));
        });
    CHECK_FALSE(loader.request(1, "a.tif", 10.0, 20.0, 64, kPlain));
    REQUIRE(settle(loader).size() == 1);
    CHECK(reads == 1);

    // The same picture under another key: from memory, before the call
    // returns.
    CHECK(loader.request(2, "a.tif", 10.4, 19.6, 64, kPlain));
    auto hit = loader.take_ready();
    REQUIRE(hit.size() == 1);
    CHECK(hit[0].key == 2);
    CHECK(hit[0].picture->width == 10);
    CHECK(reads == 1);

    // Python rounds a half to the even neighbour: 10.5 is 10, 11.5 is 12.
    CHECK(loader.request(3, "a.tif", 10.5, 20.0, 64, kPlain));
    CHECK_FALSE(loader.request(4, "a.tif", 11.5, 20.0, 64, kPlain));
    settle(loader);

    // Another size, other settings, another salt: other pictures.
    CHECK_FALSE(loader.request(5, "a.tif", 10.0, 20.0, 32, kPlain));
    DisplaySettings grey;
    grey.mode = DisplaySettings::Mode::Single;
    CHECK_FALSE(loader.request(6, "a.tif", 10.0, 20.0, 64, grey));
    settle(loader);
    const int before = reads;
    loader.set_cache_salt("map-oriented");
    CHECK_FALSE(loader.request(7, "a.tif", 10.0, 20.0, 64, kPlain));
    settle(loader);
    CHECK(reads == before + 1);
    loader.set_cache_salt("");
    CHECK(loader.request(8, "a.tif", 10.0, 20.0, 64, kPlain));

    loader.clear_cache();
    CHECK(loader.cache_count() == 0);
    CHECK(loader.cache_bytes() == 0);
    CHECK_FALSE(loader.request(9, "a.tif", 10.0, 20.0, 64, kPlain));
    settle(loader);
}

TEST_CASE("Only a key's newest request is delivered", "[snippet_loader]") {
    Gate gate;
    std::atomic<int> reads = 0;
    SnippetLoader loader(
        1, [&](const std::string&, double x, double y, int, const DisplaySettings&) {
            ++reads;
            gate.wait();
            return std::optional(marked(x, y));
        });
    // Key 1's first read is held; its second waits behind it, then its
    // third replaces the second before that is read.
    loader.request(1, "a.tif", 10.0, 10.0, 64, kPlain);
    gate.until_held();
    loader.request(1, "a.tif", 20.0, 20.0, 64, kPlain);
    loader.request(1, "a.tif", 30.0, 30.0, 64, kPlain);
    loader.request(2, "a.tif", 40.0, 40.0, 64, kPlain);
    loader.cancel(2);
    gate.open();
    const auto got = settle(loader);
    REQUIRE(got.size() == 1);
    CHECK(got[0].key == 1);
    CHECK(got[0].picture->width == 30);
    // The first read was under way and landed in the cache's stead of
    // nothing: superseded, it is neither delivered nor kept. The queued
    // second, and the cancelled key 2, were never read.
    CHECK(reads == 2);
    CHECK(loader.cache_count() == 1);
}

TEST_CASE("A cache hit retires the read in flight", "[snippet_loader]") {
    Gate gate;
    SnippetLoader loader(
        1, [&](const std::string&, double x, double y, int, const DisplaySettings&) {
            if (x == 10.0) gate.wait();
            return std::optional(marked(x, y));
        });
    loader.request(9, "a.tif", 50.0, 50.0, 64, kPlain);
    settle(loader);
    // Key 1 is being read at 10; then asked for at 50, which is cached.
    loader.request(1, "a.tif", 10.0, 10.0, 64, kPlain);
    gate.until_held();
    CHECK(loader.request(1, "a.tif", 50.0, 50.0, 64, kPlain));
    gate.open();
    const auto got = settle(loader);
    REQUIRE(got.size() == 1);
    CHECK(got[0].picture->width == 50);
}

TEST_CASE("The cache is held to its bytes, the least used going first",
          "[snippet_loader]") {
    // Pictures of 10 x 10 x 3 = 300 bytes; room for three.
    SnippetLoader loader(
        1,
        [](const std::string&, double x, double, int, const DisplaySettings&) {
            return std::optional(marked(10.0, 10.0, static_cast<std::uint8_t>(x)));
        },
        {}, {}, 900);
    for (int i = 1; i <= 3; ++i) {
        loader.request(i, "a.tif", i, 0.0, 64, kPlain);
        settle(loader);
    }
    CHECK(loader.cache_count() == 3);
    CHECK(loader.cache_bytes() == 900);
    // Using the first makes the second the oldest.
    CHECK(loader.request(11, "a.tif", 1.0, 0.0, 64, kPlain));
    loader.request(4, "a.tif", 4.0, 0.0, 64, kPlain);
    settle(loader);
    CHECK(loader.cache_bytes() == 900);
    CHECK(loader.request(12, "a.tif", 1.0, 0.0, 64, kPlain));
    CHECK(loader.request(13, "a.tif", 3.0, 0.0, 64, kPlain));
    CHECK(loader.request(14, "a.tif", 4.0, 0.0, 64, kPlain));
    CHECK_FALSE(loader.request(15, "a.tif", 2.0, 0.0, 64, kPlain));
    settle(loader);

    // A picture bigger than the whole budget is still kept, alone.
    SnippetLoader small(
        1,
        [](const std::string&, double, double, int, const DisplaySettings&) {
            return std::optional(marked(20.0, 20.0));
        },
        {}, {}, 900);
    small.request(1, "a.tif", 1.0, 0.0, 64, kPlain);
    small.request(2, "a.tif", 2.0, 0.0, 64, kPlain);
    settle(small);
    CHECK(small.cache_count() == 1);
    CHECK(small.cache_bytes() == 1200);
}

TEST_CASE("Many chips are read by image, a chunk at a time, earlier first",
          "[snippet_loader]") {
    Gate gate;
    Log log;
    SnippetLoader loader(
        1,
        [&](const std::string& path, double, double, int, const DisplaySettings&) {
            log.add("one " + path);
            gate.wait();
            return std::optional(marked(1.0, 1.0));
        },
        [&](const std::string& path,
            const std::vector<std::pair<double, double>>& centres, int,
            const DisplaySettings&) {
            log.add(path + " " + std::to_string(centres.size()) + " from " +
                    std::to_string(static_cast<int>(centres.front().first)));
            return std::vector<std::optional<RgbImage>>(
                centres.size(), marked(1.0, 1.0));
        });
    // The worker held on a single read while the page is queued.
    loader.request(1000, "held.tif", 0.0, 0.0, 64, kPlain);
    gate.until_held();
    // 100 chips, alternating between two images; x is the chip's place.
    std::vector<SnippetLoader::Item> items;
    for (int i = 0; i < 100; ++i) {
        items.push_back({i, i % 2 == 0 ? "a.tif" : "b.tif",
                         static_cast<double>(i), 0.0, kPlain});
    }
    loader.request_many(items, 64);
    gate.open();
    const auto got = settle(loader);
    CHECK(got.size() == 101);
    // Band 0 (chips 0-47): a.tif's 24 then b.tif's 24, 16 a read; band 1
    // (48-95) likewise; band 2 (96-99) last.
    CHECK(log.taken() == std::vector<std::string>{
                             "one held.tif",
                             "a.tif 16 from 0", "a.tif 8 from 32",
                             "b.tif 16 from 1", "b.tif 8 from 33",
                             "a.tif 16 from 48", "a.tif 8 from 80",
                             "b.tif 16 from 49", "b.tif 8 from 81",
                             "a.tif 2 from 96", "b.tif 2 from 97"});

    // Asked again: every one from memory, before the call returns.
    loader.request_many(items, 64);
    CHECK(loader.take_ready().size() == 100);
    CHECK(log.taken().size() == 11);
}

TEST_CASE("A scroll puts the chunks nearest the view first",
          "[snippet_loader]") {
    Gate gate;
    Log log;
    SnippetLoader loader(
        1,
        [&](const std::string&, double, double, int, const DisplaySettings&) {
            gate.wait();
            return std::optional(marked(1.0, 1.0));
        },
        [&](const std::string& path,
            const std::vector<std::pair<double, double>>& centres, int,
            const DisplaySettings&) {
            log.add(path + " from " +
                    std::to_string(static_cast<int>(centres.front().first)));
            return std::vector<std::optional<RgbImage>>(centres.size(),
                                                        std::nullopt);
        });
    loader.request(1000, "held.tif", 0.0, 0.0, 64, kPlain);
    gate.until_held();
    std::vector<SnippetLoader::Item> items;
    for (int i = 0; i < 144; ++i) {
        items.push_back({i, "a.tif", static_cast<double>(i), 0.0, kPlain});
    }
    loader.request_many(items, 64);
    // The view moved to the end: the last chips are the nearest.
    loader.reprioritise([](SnippetKey key) { return 143 - static_cast<long>(key); });
    gate.open();
    const auto got = settle(loader);
    // No picture is still a delivery: the chip has nothing to show.
    CHECK(got.size() == 145);
    CHECK(log.taken() == std::vector<std::string>{
                             "a.tif from 128", "a.tif from 112", "a.tif from 96",
                             "a.tif from 80", "a.tif from 64", "a.tif from 48",
                             "a.tif from 32", "a.tif from 16", "a.tif from 0"});
}

TEST_CASE("A cancelled page reads and delivers nothing; shutting down waits",
          "[snippet_loader]") {
    Gate gate;
    std::atomic<int> batch_reads = 0;
    SnippetLoader loader(
        1,
        [&](const std::string&, double x, double y, int, const DisplaySettings&) {
            gate.wait();
            return std::optional(marked(x, y));
        },
        [&](const std::string&,
            const std::vector<std::pair<double, double>>& centres, int,
            const DisplaySettings&) {
            ++batch_reads;
            return std::vector<std::optional<RgbImage>>(centres.size(),
                                                        marked(1.0, 1.0));
        });
    loader.request(1000, "held.tif", 5.0, 5.0, 64, kPlain);
    gate.until_held();
    std::vector<SnippetLoader::Item> items;
    for (int i = 0; i < 40; ++i) {
        items.push_back({i, "a.tif", static_cast<double>(i), 0.0, kPlain});
    }
    loader.request_many(items, 64);
    loader.cancel_all();
    gate.open();
    CHECK(settle(loader).empty());
    CHECK(batch_reads == 0);

    // Chips superseded before their chunk is read are left out of it.
    Gate second;
    std::atomic<size_t> asked = 0;
    SnippetLoader partial(
        1,
        [&](const std::string&, double x, double y, int, const DisplaySettings&) {
            second.wait();
            return std::optional(marked(x, y));
        },
        [&](const std::string&,
            const std::vector<std::pair<double, double>>& centres, int,
            const DisplaySettings&) {
            asked = centres.size();
            return std::vector<std::optional<RgbImage>>(centres.size(),
                                                        marked(1.0, 1.0));
        });
    partial.request(1000, "held.tif", 5.0, 5.0, 64, kPlain);
    second.until_held();
    std::vector<SnippetLoader::Item> eight(items.begin(), items.begin() + 8);
    partial.request_many(eight, 64);
    partial.cancel(2);
    partial.cancel(5);
    second.open();
    const auto got = settle(partial);
    CHECK(got.size() == 7);         // the held one and six chips
    CHECK(asked == 6);

    // Shutting down waits for the read under way, delivers nothing more,
    // and the loader serves again.
    Gate third;
    SnippetLoader closing(
        1, [&](const std::string&, double x, double y, int, const DisplaySettings&) {
            third.wait();
            return std::optional(marked(x, y));
        });
    closing.request(1, "a.tif", 5.0, 5.0, 64, kPlain);
    third.until_held();
    closing.request(2, "a.tif", 6.0, 6.0, 64, kPlain);
    std::thread opener([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        third.open();
    });
    // Until the read is let go, 50 ms on, shutdown waits.
    closing.shutdown();
    CHECK(closing.idle());
    opener.join();
    CHECK(closing.take_ready().empty());
    closing.request(3, "a.tif", 7.0, 7.0, 64, kPlain);
    const auto again = settle(closing);
    REQUIRE(again.size() == 1);
    CHECK(again[0].key == 3);
}
