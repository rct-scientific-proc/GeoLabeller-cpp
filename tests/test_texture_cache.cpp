// The texture cache's bookkeeping, with counting stand-ins for OpenGL:
// a picture uploaded once however often it is drawn, the budget kept by
// giving up the least recently drawn, never one drawn this frame.

#include <memory>
#include <set>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "view/texture_cache.h"

using namespace geolabeller;
using geolabeller::raster::RgbImage;
using geolabeller::view::TextureCache;

namespace {

std::shared_ptr<const RgbImage> picture(int side) {
    auto made = std::make_shared<RgbImage>();
    made->width = side;
    made->height = side;
    made->rgb.assign(static_cast<size_t>(side) * side * 3, 9);
    return made;
}

struct Card {
    unsigned next = 1;
    std::set<unsigned> live;
    int uploads = 0;
    TextureCache cache(size_t budget) {
        return TextureCache(
            [this](const RgbImage&) {
                ++uploads;
                live.insert(next);
                return next++;
            },
            [this](unsigned texture) { REQUIRE(live.erase(texture) == 1); },
            budget);
    }
};

}  // namespace

TEST_CASE("A picture is uploaded once, whatever asks for it",
          "[texture_cache]") {
    Card card;
    {
        TextureCache cache = card.cache(1u << 20);
        const auto a = picture(10);
        const unsigned texture = cache.texture_of(a);
        CHECK(texture != 0);
        CHECK(cache.texture_of(a) == texture);
        const auto same = a;
        CHECK(cache.texture_of(same) == texture);
        CHECK(card.uploads == 1);
        CHECK(cache.bytes() == 400);
        CHECK(cache.texture_of(nullptr) == 0);
        CHECK(cache.texture_of(std::make_shared<RgbImage>()) == 0);
        CHECK(cache.count() == 1);
    }
    // Gone with the cache.
    CHECK(card.live.empty());
}

TEST_CASE("The least recently drawn go first, never one drawn this frame",
          "[texture_cache]") {
    Card card;
    // 10 x 10 pictures are 400 bytes on the card: room for three.
    TextureCache cache = card.cache(1200);
    std::vector<std::shared_ptr<const RgbImage>> pictures;
    for (int i = 0; i < 5; ++i) pictures.push_back(picture(10));

    // A page of five drawn in one frame: all kept while it is drawn.
    std::vector<unsigned> textures;
    for (const auto& one : pictures) textures.push_back(cache.texture_of(one));
    cache.end_frame();
    CHECK(cache.count() == 5);
    CHECK(cache.bytes() == 2000);

    // Next frame draws the last two and the first: the second and third,
    // drawn longest ago, go.
    CHECK(cache.texture_of(pictures[3]) == textures[3]);
    CHECK(cache.texture_of(pictures[4]) == textures[4]);
    CHECK(cache.texture_of(pictures[0]) == textures[0]);
    cache.end_frame();
    CHECK(cache.count() == 3);
    CHECK(cache.bytes() == 1200);
    CHECK(card.live == std::set<unsigned>{textures[0], textures[3],
                                          textures[4]});
    // Drawn again, the second is uploaded again.
    CHECK(cache.texture_of(pictures[1]) != textures[1]);
    CHECK(card.uploads == 6);
    cache.end_frame();
    CHECK(cache.count() == 3);
    CHECK(card.live.count(textures[3]) == 0);   // the least recent then

    cache.clear();
    CHECK(cache.count() == 0);
    CHECK(cache.bytes() == 0);
    CHECK(card.live.empty());
}

TEST_CASE("A texture outlives no picture it was made from",
          "[texture_cache]") {
    Card card;
    TextureCache cache = card.cache(1u << 20);
    auto gone = picture(10);
    const unsigned first = cache.texture_of(gone);
    cache.end_frame();
    gone.reset();
    // The picture let go: its texture goes at the end of the next frame.
    cache.end_frame();
    CHECK(cache.count() == 0);
    CHECK(card.live.empty());

    // A new picture at a dead one's address is not taken for it.
    auto one = picture(10);
    const unsigned made = cache.texture_of(one);
    const RgbImage* address = one.get();
    one.reset();
    auto next = picture(10);
    if (next.get() == address) {
        CHECK(cache.texture_of(next) != made);
    }
    CHECK(first != 0);
}
