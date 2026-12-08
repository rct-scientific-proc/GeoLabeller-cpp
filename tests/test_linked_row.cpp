// The Snippet Editor's linked row, as the Python app's LinkedRow
// (app/snippet_editor/linked_row.py) shows an object: its views by image
// name then label id, the title, the All as buttons while the classes
// differ, the view in hand, the captions - and when the pictures are to be
// read again.

#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "view/linked_row.h"

using namespace geolabeller;
using namespace geolabeller::view;

namespace {

SnippetEntry view_of(LabelId id, const std::string& image, const std::string& cls,
                     const std::string& object, double x = 10.0) {
    SnippetEntry entry;
    entry.label_id = id;
    entry.image_name = image;
    entry.image_path = "C:/imagery/" + image + ".tif";
    entry.class_name = cls;
    entry.object_id = object;
    entry.pixel_x = x;
    entry.pixel_y = 20.0;
    return entry;
}

}  // namespace

TEST_CASE("The linked row shows the object in hand", "[linked_row]") {
    std::vector<SnippetEntry> all = {
        view_of(5, "b", "boat", "o1"), view_of(3, "a", "ship", "o1"),
        view_of(9, "b", "boat", "o1"), view_of(4, "c", "boat", "o2"),
        view_of(7, "z", "plane", "o3"),
    };
    LinkedRow row;
    CHECK_FALSE(row.visible());
    row.show_for(&all[0], all);
    REQUIRE(row.visible());
    CHECK(row.ids() == std::vector<LabelId>{3, 5, 9});
    CHECK(row.current() == LabelId{5});
    // Two labels on one image: the count says so.
    CHECK(row.title() ==
          "This object: 3 labels in 2 images  -  classes differ: boat, ship");
    REQUIRE(row.class_buttons().size() == 2);
    CHECK(row.class_buttons()[0] == std::make_pair(std::string("boat"), 2));
    CHECK(row.class_buttons()[1] == std::make_pair(std::string("ship"), 1));
    const auto first = row.generation();

    // The same views, recaptioned only.
    all[2].class_name = "ship";
    row.show_for(&all[2], all);
    CHECK(row.generation() == first);
    CHECK(row.current() == LabelId{9});
    CHECK(row.class_buttons()[0] == std::make_pair(std::string("ship"), 2));

    // A view moved: its picture is read again.
    all[1].pixel_x = 99.0;
    row.show_for(&all[0], all);
    CHECK(row.generation() == first + 1);

    // A label alone hides the row, and has nothing to unlink.
    row.show_for(&all[4], all);
    CHECK_FALSE(row.visible());
    CHECK_FALSE(row.current());
    CHECK(row.class_buttons().empty());
    row.show_for(nullptr, all);
    CHECK_FALSE(row.visible());

    // Shown again after hiding: read again.
    const auto hidden = row.generation();
    row.show_for(&all[0], all);
    CHECK(row.generation() == hidden + 1);
    row.redraw();
    CHECK(row.generation() == hidden + 2);
}

TEST_CASE("The linked row's words", "[linked_row]") {
    std::vector<SnippetEntry> all = {view_of(1, "a", "boat", "o1"),
                                     view_of(2, "b", "boat", "o1")};
    all[0].group_id = "G-12";
    LinkedRow row;
    row.show_for(&all[0], all);
    CHECK(row.title() == "This object in 2 images - G-12");
    CHECK(row.class_buttons().empty());
    all[1].group = "coast/north";
    CHECK(LinkedRow::caption(all[1], "  [r/3]") == "b\nboat  [r/3]\ncoast/north");
    CHECK(LinkedRow::caption(all[0], "") == "a\nboat");
    std::vector<const SnippetEntry*> one_image = {&all[0], &all[0]};
    CHECK(LinkedRow::count_text(one_image) == "This object: 2 labels in 1 image");
}

TEST_CASE("The linked row lists views by image name before label id",
          "[linked_row]") {
    // The image a view is on decides its place, whatever its label id.
    std::vector<SnippetEntry> all = {view_of(1, "pass_2", "boat", "o1"),
                                     view_of(7, "pass_1", "boat", "o1"),
                                     view_of(4, "pass_2", "boat", "o1")};
    LinkedRow row;
    row.show_for(&all[0], all);
    CHECK(row.ids() == std::vector<LabelId>{7, 1, 4});
}
