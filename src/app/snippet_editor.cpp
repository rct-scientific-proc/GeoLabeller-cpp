#include "app/snippet_editor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <tuple>

#include <imgui_stdlib.h>

#include "core/orientation_math.h"
#include "core/python_text.h"
#include "raster/display_read.h"
#include "raster/image_header.h"
#include "view/snippet_entry.h"

namespace geolabeller::app {

namespace {

constexpr const char* kTitle = "Snippet Editor";

// What is remembered between sessions: the Python app's keys.
constexpr const char* kViewKey = "snippet_editor/view";
constexpr const char* kStripWidthKey = "snippet_editor/strip_width";
constexpr const char* kColumnWidthKey = "snippet_editor/column_width";
constexpr const char* kSectionsOffKey = "snippet_editor/sections_off";
constexpr const char* kToolKey = "snippet_editor/tool";
constexpr const char* kClassLinkedKey = "snippet_editor/class_change_linked";
constexpr const char* kGridModeKey = "snippet_editor/grid_mode";
constexpr const char* kOnePerObjectKey = "snippet_editor/one_per_object";
constexpr const char* kContextKey = "snippet_editor/context_on";
constexpr const char* kContextFactorKey = "snippet_editor/context_factor";
constexpr const char* kPointKey = "snippet_editor/label_point";
constexpr const char* kSizeLinkedKey = "snippet_editor/size_linked";
constexpr const char* kAdvanceRatingKey = "snippet_editor/advance_after_rating";
constexpr const char* kRemoveTitle = "Remove Label";

constexpr const char* kToolNone = "none";
constexpr const char* kToolMove = "move";
constexpr const char* kToolPaint = "paint";
constexpr const char* kToolOrient = "orient";
constexpr const char* kToolMeasure = "measure";

constexpr float kMinDragPx = 6.0f;      // shorter is a click, not a drag

// The sections, in the column's order, and their headers.
struct SectionName {
    const char* key;
    const char* title;
};
constexpr SectionName kSections[] = {
    {"notes", "Notes"},         {"orientation", "Orientation"},
    {"masks", "Masks"},         {"size", "Size"},
    {"confidence", "Confidence"}, {"review", "Review"},
};

// A section's line under its header for the view now ("" for none): the
// Python sections' view_changed.
const char* view_note(const std::string& key, bool single) {
    if (single) return "";
    if (key == "notes") {
        return "Notes are written in the Single view - double-click a "
               "snippet to open it there.";
    }
    if (key == "masks") {
        return "Masks are painted in the Single view - double-click a "
               "snippet to open it there.";
    }
    if (key == "size") {
        return "Sizes are measured in the Single view - double-click a "
               "snippet to open it there.";
    }
    if (key == "confidence") {
        return "Ratings are given in the Single view - double-click a "
               "snippet to open it there.";
    }
    if (key == "review") {
        return "In the Grid view, pick Review above the snippets to mark a "
               "page at a time.";
    }
    return "";
}

constexpr const char* kToolSuffix =
    "  Wheel zooms to the cursor (kept for the next snippet), Shift+drag "
    "pans; Space / Ctrl+Space step.";
constexpr const char* kNoToolHint =
    "No tool in hand: switch Masks, Orientation or Size on for one, or pick "
    "Move label (V).";

const char* grid_hint(const std::string& mode) {
    return mode == view::kGridReview
               ? "Click a snippet to reject it (again to take that back); "
                 "right-click flags it to look at again. Double-click opens it "
                 "in the Single view. Ctrl+click and Shift+click pick snippets "
                 "for Change class."
               : "Drag across a snippet from the object's tail to its nose to "
                 "set its orientation; right-click clears it. A click picks "
                 "it, Ctrl+click and Shift+click pick more, for Change class.";
}

constexpr ImU32 kCanvasGround = IM_COL32(30, 30, 30, 255);
constexpr ImU32 kFrameLine = IM_COL32(255, 235, 90, 255);
constexpr ImU32 kSurroundShade = IM_COL32(0, 0, 0, 110);
constexpr ImU32 kSelectColour = IM_COL32(60, 160, 255, 255);
constexpr ImU32 kSelectTint = IM_COL32(60, 160, 255, 45);
constexpr ImU32 kManualColour = IM_COL32(255, 170, 0, 255);
constexpr ImU32 kDerivedColour = IM_COL32(175, 110, 255, 255);
constexpr ImU32 kAccepted = IM_COL32(70, 200, 100, 255);
constexpr ImU32 kRejected = IM_COL32(235, 70, 70, 255);
constexpr ImU32 kRecheck = IM_COL32(255, 200, 60, 255);
// Measured lines wear the cyan the map's measured labels do; a line being
// drawn, a lighter one.
constexpr ImU32 kMeasureColour = IM_COL32(0, 200, 255, 255);
constexpr ImU32 kLinePreview = IM_COL32(0, 220, 255, 255);
constexpr ImVec4 kNoteInk{0xb2 / 255.0f, 0x6a / 255.0f, 0x00 / 255.0f, 1.0f};
constexpr ImVec4 kSavedInk{0x2e / 255.0f, 0x7d / 255.0f, 0x32 / 255.0f, 1.0f};
constexpr ImVec4 kUnsavedInk{0xb2 / 255.0f, 0x6a / 255.0f, 0x00 / 255.0f, 1.0f};
constexpr int kPointRingPx = 6;

std::vector<std::string> split_commas(const std::string& text) {
    std::vector<std::string> out;
    std::stringstream stream(text);
    std::string part;
    while (std::getline(stream, part, ',')) {
        if (!part.empty()) out.push_back(part);
    }
    return out;
}

std::string zoom_text(double scale) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "Zoom: %.3gx", scale);
    return buffer;
}

// A button that looks pressed while ``on``: the Python window's checkable
// buttons.
// The next item, ``width`` wide, beside the one before while it still
// fits on that line; else at the start of the next. The rows of tools wrap
// as the window narrows, as Qt's would be pushed wider, rather than run off
// its edge. ``gap``: the room before it, ItemSpacing's when negative.
void flow(float width, float gap = -1.0f) {
    const float spacing = gap < 0.0f ? ImGui::GetStyle().ItemSpacing.x : gap;
    const float right =
        ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + spacing + width <= right) {
        ImGui::SameLine(0.0f, spacing);
    }
    ImGui::AlignTextToFramePadding();
}

float text_width(const char* text) {
    return ImGui::CalcTextSize(text, nullptr, true).x;
}

float button_width(const char* text) {
    return text_width(text) + ImGui::GetStyle().FramePadding.x * 2.0f;
}

// A label and the field after it, kept on one line.
float labelled_width(const char* label, float field) {
    return text_width(label) + ImGui::GetStyle().ItemSpacing.x + field;
}

bool toggle_button(const char* label, bool on, bool enabled = true) {
    if (on) {
        ImGui::PushStyleColor(ImGuiCol_Button,
                              ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    }
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::Button(label);
    ImGui::EndDisabled();
    if (on) ImGui::PopStyleColor();
    return pressed;
}

ImVec2 add(ImVec2 a, ImVec2 b) { return ImVec2(a.x + b.x, a.y + b.y); }

void draw_arrow(ImDrawList* draw, ImVec2 start, ImVec2 end, ImU32 colour) {
    draw->AddLine(start, end, colour, 2.0f);
    const float angle = std::atan2(end.y - start.y, end.x - start.x);
    const float head = 10.0f;
    const ImVec2 left(end.x - head * std::cos(angle - 0.5f),
                      end.y - head * std::sin(angle - 0.5f));
    const ImVec2 right(end.x - head * std::cos(angle + 0.5f),
                       end.y - head * std::sin(angle + 0.5f));
    draw->AddTriangleFilled(end, left, right, colour);
}

// A measured line: no head - a length has no direction - with a tick at
// each end and what it measures just past the far end (a length and a
// width usually cross at the middle, and two captions on one spot read as
// neither).
void draw_measure(ImDrawList* draw, ImVec2 start, ImVec2 end, const std::string& caption) {
    draw->AddLine(start, end, kMeasureColour, 2.0f);
    const float length = std::hypot(end.x - start.x, end.y - start.y);
    if (length <= 0.0f) return;
    const float nx = -(end.y - start.y) / length * 5.0f;
    const float ny = (end.x - start.x) / length * 5.0f;
    for (const ImVec2& point : {start, end}) {
        draw->AddLine(ImVec2(point.x - nx, point.y - ny), ImVec2(point.x + nx, point.y + ny),
                      kMeasureColour, 2.0f);
    }
    if (caption.empty()) return;
    const float ux = (end.x - start.x) / length;
    const float uy = (end.y - start.y) / length;
    // Qt draws text from its baseline; ImGui from its top.
    draw->AddText(ImVec2(end.x + ux * 8.0f + 2.0f,
                         end.y + uy * 8.0f + 4.0f - ImGui::GetFontSize() * 0.8f),
                  kMeasureColour, caption.c_str());
}

}  // namespace

const std::vector<SnippetEditor::Tool>& SnippetEditor::tools() {
    // Each section's, in the sections' order, then Move label.
    static const std::vector<Tool> list = {
        {"orient", "Orient",
         "Drag from the object's tail to its nose to set its\norientation; "
         "right-click clears it.",
         'O', "orientation"},
        {"paint", "Paint masks",
         "Left-drag paints the active mask, right-drag erases; [ and ] make "
         "the brush smaller and larger.\nHold H to look under the masks.",
         'P', "masks"},
        {"polygon", "Polygon",
         "Click round the object, then double-click or press Enter to fill "
         "the shape into the active mask.\nBegin with a right-click to cut the "
         "shape out instead. Right-click or Backspace takes back the last "
         "corner; Escape gives the shape up.",
         'G', "masks"},
        {"wand", "Wand",
         "Click the object: the connected pixels that look like the one "
         "clicked join the active mask; a right-click takes them out of "
         "it.\nKeep the button down and drag right or left to take in more "
         "or less (Tolerance), then let go.",
         'D', "masks"},
        {"measure", "Measure",
         "Left-drag draws the length, then the width, in metres on the\n"
         "ground. Right-click clears them.",
         'M', "size"},
        {"move", "Move label",
         "Click where the label belongs, and it moves there - on this "
         "image.\nMasks, orientation and size stay with the imagery they "
         "were drawn on.",
         'V', nullptr},
    };
    return list;
}

SnippetEditor::SnippetEditor(view::Session& session, Settings& settings,
                             bool for_picture, Post post,
                             std::function<void()> wake)
    : session_(session),
      settings_(settings),
      for_picture_(for_picture),
      post_(std::move(post)),
      grid_(strip_),
      sections_(strip_, [this](const std::string& path) { return geo_of(path); }),
      thumbs_(4, {}, {}, wake),
      cells_(4, {}, {}, wake),
      textures_(render::upload_rgb_texture, render::release_texture) {
    strip_.on_picked = [this](const view::SnippetEntry* entry) {
        entry_picked(entry);
    };
    strip_.on_rebuilt = [this](bool chosen_anew) { strip_rebuilt(chosen_anew); };
    grid_.on_review_marked = [this](LabelId id, const std::string& status) {
        session_.set_label_review(id, status);
        own_edit();
        strip_.refresh(id);
    };
    grid_.on_reviews_marked = [this](const std::vector<LabelId>& ids,
                                     const std::string& status) {
        session_.set_labels_review(ids, status);
        own_edit();
        strip_.refresh_many(ids);
    };
    grid_.on_classes_requested = [this](const std::vector<LabelId>& ids,
                                        const std::string& name) {
        // The list follows at the next frame: a class change can take
        // snippets out of it.
        session_.set_labels_class(ids, name, "picked");
    };
    grid_.on_open_requested = [this](LabelId id) {
        if (strip_.select(id)) set_view(true);
    };
    wire_sections();
    wire_masks();
    for (const SectionName& section : kSections) sections_shown_[section.key] = true;
    restore_settings();
}

SnippetEditor::~SnippetEditor() {
    thumbs_.shutdown();
    cells_.shutdown();
}

// -- opening and closing -----------------------------------------------------------

void SnippetEditor::open() {
    if (!open_) {
        // Nothing was followed while it was shut: start from the project.
        seen_serial_ = ~std::uint64_t{0};
        seen_epoch_ = ~std::uint64_t{0};
    }
    open_ = true;
    raise_ = true;
    save_key_.reset();
    follow();
}

void SnippetEditor::close() {
    if (!open_) return;
    // A mark shown but not stored goes in first, as before any step away.
    grid_.flush_review();
    save_settings();
    open_ = false;
    focused_ = false;
    // Nothing read for a closed window; the readers serve again when it
    // is shown again.
    thumbs_.cancel_all();
    cells_.cancel_all();
    ++shown_.ticket;
    shown_.reading = false;
    textures_.clear();
    thumb_pictures_.clear();
    thumb_asked_.clear();
    cell_pictures_.clear();
    cells_asked_.clear();
    shown_.picture.clear();
}

void SnippetEditor::closing() {
    if (open_) {
        grid_.flush_review();
        save_settings();
    }
    thumbs_.shutdown();
    cells_.shutdown();
}

bool SnippetEditor::loading() const {
    if (!open_) return false;
    return shown_.reading || !thumbs_.idle() || !cells_.idle();
}

bool SnippetEditor::animating() const {
    return open_ && grid_.review_waiting();
}

std::optional<LabelId> SnippetEditor::in_hand() const {
    if (!open_ || !single_) return std::nullopt;
    return strip_.current_id();
}

void SnippetEditor::redraw_snippets() {
    if (!open_) return;
    // The class, the filter and the snippet in hand kept; every picture
    // read again under the new settings.
    strip_.refill();
    linked_.redraw();
    cells_asked_.clear();
}

// -- following the project --------------------------------------------------------------

void SnippetEditor::follow() {
    if (session_.project_epoch() == seen_epoch_ &&
        session_.edit_serial() == seen_serial_) {
        return;
    }
    reseat();
}

void SnippetEditor::reseat() {
    seen_epoch_ = session_.project_epoch();
    seen_serial_ = session_.edit_serial();
    const Project& project = session_.project();
    classes_ = project.classes;
    grid_.set_classes(classes_);
    strip_.set_known_classes(classes_);
    // The view of an object on the image the map shows stands for it.
    std::string shown;
    if (const view::Layer* layer = session_.scene().get(session_.active_image())) {
        shown = layer->path;
    }
    strip_.set_shown_image(shown);
    strip_.set_labels(view::snippet_entries(project));
    show_class();
    // The names the Masks section offers: given again when the project's
    // change (another project, Mask Names edited on the map's side).
    std::vector<std::string> presets = session_.mask_name_presets();
    if (!mask_presets_ || *mask_presets_ != presets) {
        masks_.set_mask_names(presets);
        mask_presets_ = std::move(presets);
    }
    // The Grid's pictures asked for again: a cell can be the same label
    // moved, or under other Display Settings. The cache serves the rest.
    cells_asked_.clear();
}

void SnippetEditor::own_edit() {
    // The list already shows it: nothing to fill again for this edit.
    seen_serial_ = session_.edit_serial();
}

void SnippetEditor::in_place(const std::function<void()>& edit) {
    const bool current = seen_epoch_ == session_.project_epoch() &&
                         seen_serial_ == session_.edit_serial();
    edit();
    if (current) own_edit();
}

// -- the sections ---------------------------------------------------------------------------

void SnippetEditor::wire_sections() {
    // Each value to the Session as the Python main window's handler of it:
    // one undo step, or one for the reports made in one turn (a heading or
    // a size carried to the linked labels).
    view::SectionOut& out = sections_.out;
    out.orientation_changed = [this](LabelId id, std::optional<double> rad,
                                     std::optional<double> deg, bool derived) {
        in_place([&] { session_.set_label_orientation(id, rad, deg, derived); });
    };
    out.size_changed = [this](LabelId id, std::optional<double> length,
                              std::optional<double> width) {
        in_place([&] { session_.set_label_size(id, length, width); });
    };
    out.confidence_changed = [this](LabelId id, int value) {
        in_place([&] { session_.set_label_confidence(id, value); });
    };
    out.confidences_changed = [this](const std::vector<LabelId>& ids, int value) {
        in_place([&] { session_.set_labels_confidence(ids, value); });
    };
    out.review_changed = [this](LabelId id, const std::string& status) {
        in_place([&] { session_.set_label_review(id, status); });
    };
    out.reviews_changed = [this](const std::vector<LabelId>& ids,
                                 const std::string& status) {
        in_place([&] { session_.set_labels_review(ids, status); });
    };
    out.description_changed = [this](LabelId id, const std::string& text) {
        in_place([&] { session_.set_description(id, text); });
    };
    // Every linked label takes the name, and the list shows it on each:
    // filled again, as the Python window's refresh after it.
    out.group_id_changed = [this](LabelId id, const std::string& text) {
        session_.set_group_id(id, text);
    };
    // The list follows, and lands on the next snippet.
    out.remove_requested = [this](LabelId id) { session_.remove_label(id); };
    out.advance_requested = [this] { strip_.cycle(1); };
    sections_.after_edit = [this](const std::vector<LabelId>& ids) {
        for (LabelId id : ids) {
            grid_.refresh_caption(id);
            grid_.refresh_review(id);
        }
        linked_.show_for(strip_.current_entry(), strip_.entries());
    };
}

bool SnippetEditor::section_on(const char* key) const {
    const auto found = sections_shown_.find(key);
    return found != sections_shown_.end() && found->second;
}

const ImageEntry* SnippetEditor::geo_of(const std::string& path) {
    // Read from the file rather than trusted from the project's record, so
    // a heading is right even for labels written before the project kept
    // transforms. A CRS with no way to the ground (a site grid) is no CRS
    // here: the pixel angle only, and no metres.
    auto found = geo_cache_.find(path);
    if (found == geo_cache_.end()) {
        std::optional<ImageEntry> image;
        const HeaderReader& read = session_.header_reader();
        std::optional<FileHeader> header;
        if (read) header = read(path);
        if (header) {
            ImageEntry entry;
            entry.path = path;
            entry.original_width = header->width;
            entry.original_height = header->height;
            if (header->affine && !header->crs.empty() && crs_has_ground(header->crs)) {
                entry.affine = header->affine;
                entry.crs_epsg = header->crs.epsg;
                if (!header->crs.epsg) entry.crs_wkt = header->crs.wkt;
            }
            image = std::move(entry);
        }
        found = geo_cache_.emplace(path, std::move(image)).first;
    }
    return found->second ? &*found->second : nullptr;
}

std::array<int, 2> SnippetEditor::shown_corner(const view::SnippetEntry& entry) {
    // The file's own size; a file that will not open, the size the project
    // recorded - as the read itself places the window.
    const int shown = view::shown_size(snippet_size_, context_factor());
    std::optional<std::array<int, 2>> dims = entry.image_size;
    if (const ImageEntry* image = geo_of(entry.image_path)) {
        dims = std::array<int, 2>{image->original_width, image->original_height};
    }
    if (!dims || (*dims)[0] <= 0 || (*dims)[1] <= 0) return {0, 0};
    const raster::Window window =
        raster::snippet_frame(entry.pixel_x, entry.pixel_y, shown, (*dims)[0], (*dims)[1]);
    return {window.x, window.y};
}

std::array<int, 2> SnippetEditor::window_corner() const {
    return {shown_.window.x, shown_.window.y};
}

void SnippetEditor::remove_in_hand() {
    if (!sections_.review.enabled()) return;
    if (sections_.review.removal_losses().empty()) {
        sections_.review.remove();
        return;
    }
    remove_asked_ = sections_.orientation.in_hand();
    remove_question_ = sections_.review.removal_question();
    remove_open_ = true;
}

void SnippetEditor::wire_masks() {
    // A label's whole new list of masks: onto its entry, which the next
    // show() is given, and to the Session as one step (the Python main
    // window's _on_masks_changed).
    masks_.on_masks_changed = [this](LabelId id, const Json& masks) {
        if (view::SnippetEntry* entry = strip_.entry(id)) entry->masks = masks;
        in_place([&] { session_.set_label_masks(id, masks); });
    };
    masks_.on_mask_names_changed = [this](const std::vector<std::string>& names) {
        in_place([&] { session_.add_mask_name(names); });
        mask_presets_ = session_.mask_name_presets();
    };
    masks_.on_message = [this](const std::string& title, const std::string& text) {
        mask_box_ = std::make_pair(title, text);
        mask_box_open_ = true;
    };
}

bool SnippetEditor::section_key(char letter, bool delete_key) {
    switch (sections_.key(letter, delete_key, section_on("size"),
                          section_on("confidence"), section_on("review"))) {
        case view::SnippetSections::KeyResult::Taken:
            return true;
        case view::SnippetSections::KeyResult::AskRemove:
            remove_in_hand();
            return true;
        case view::SnippetSections::KeyResult::NotMine:
            break;
    }
    return false;
}

void SnippetEditor::entry_picked(const view::SnippetEntry* entry) {
    scroll_to_current_ = true;
    show_class();
    linked_.show_for(entry, strip_.entries());
    show_entry(entry);
}

void SnippetEditor::strip_rebuilt(bool chosen_anew) {
    grid_.strip_rebuilt(chosen_anew);
    // The rows' pictures are asked for again as they come into view: the
    // cache serves the ones already read at once.
    thumb_pictures_.clear();
    thumb_asked_.clear();
    thumbs_.cancel_all();
}

// -- the Single view's snippet ------------------------------------------------------------

DisplaySettings SnippetEditor::display_for(const view::SnippetEntry& entry) const {
    return resolve(session_.project().display_settings, entry.group);
}

void SnippetEditor::show_entry(const view::SnippetEntry* entry) {
    const std::uint64_t ticket = ++tickets_;
    shown_.ticket = ticket;
    line_start_.reset();
    // A stroke under way stays on the snippet it was painted on.
    masks_.finish_stroke();
    // The sections show it too - after a note still being typed is stored
    // on the snippet it was typed on - whenever the snippet is shown again
    // (another size, the context window), as the Python window's.
    sections_.show_entry(entry != nullptr ? strip_.entry(entry->label_id) : nullptr,
                         entry != nullptr ? shown_corner(*entry)
                                          : std::array<int, 2>{0, 0});
    if (entry == nullptr) {
        shown_.id = 0;
        shown_.reading = false;
        shown_.unreadable = false;
        shown_.source.reset();
        shown_.picture.clear();
        view_.set_snippet(snippet_size_, snippet_size_, std::nullopt);
        masks_.show(nullptr);
        return;
    }
    // The window read and shown: the snippet, or the context window
    // around it.
    const int size = snippet_size_;
    const int shown = view::shown_size(size, context_factor());
    shown_.reading = true;
    post_([this, ticket, size, shown, id = entry->label_id,
           path = entry->image_path, px = entry->pixel_x, py = entry->pixel_y,
           recorded = entry->image_size, settings = display_for(*entry)] {
        struct Read {
            bool readable = false;
            raster::Window window;
            std::optional<raster::Window> frame;
            std::optional<raster::RgbImage> picture;
            // For the masks' statistics: the raw values and no-data.
            std::optional<RawWindow> raw;
            std::optional<double> nodata;
            std::optional<std::array<int, 2>> dims;
        };
        auto read = std::make_shared<Read>();
        std::optional<std::array<int, 2>> dims = recorded;
        if (const auto raw = raster::read_label_window_raw(path, px, py, shown)) {
            read->readable = true;
            read->window = raw->frame;
            read->raw = view::raw_window_of(*raw);
            read->nodata = raw->nodata;
        }
        if (!dims) {
            if (const auto header = raster::read_header(path)) {
                dims = std::array<int, 2>{header->width, header->height};
            }
        }
        if (!read->readable) {
            // The file would not open: the frame from the size the project
            // recorded, and nothing to be edited.
            read->window = dims ? raster::snippet_frame(px, py, shown, (*dims)[0],
                                                        (*dims)[1])
                                : raster::Window{0, 0, shown, shown};
        }
        if (shown != size && dims) {
            read->frame = view::frame_in_window(px, py, size, (*dims)[0],
                                                (*dims)[1], read->window);
        }
        read->dims = dims;
        raster::RgbImage picture;
        if (read->readable &&
            raster::read_label_snippet(path, px, py, shown, settings, picture) ==
                raster::ReadResult::Drawn) {
            read->picture = std::move(picture);
        }
        session_.deliver([this, ticket, id, px, py, path, read] {
            if (ticket != shown_.ticket) return;    // another since
            shown_.reading = false;
            shown_.id = id;
            shown_.unreadable = !read->readable;
            shown_.window = read->window;
            shown_.source = read->picture;
            const raster::Window& window = read->window;
            sections_.size.set_corner({window.x, window.y});
            view_.set_snippet(window.width, window.height,
                              std::make_pair(px - window.x, py - window.y));
            view_.set_frame(read->frame);
            if (read->frame && !view_.zoom_kept()) {
                // A window larger than the view would open on its corner:
                // the snippet's own frame goes to the middle.
                view_.centre_on(read->frame->x + read->frame->width / 2.0,
                                read->frame->y + read->frame->height / 2.0);
            }
            // The masks of the label as its entry holds them now, over the
            // window read.
            view::MaskSnippet snippet;
            snippet.label_id = id;
            snippet.image_path = path;
            if (const view::SnippetEntry* entry = strip_.entry(id)) {
                snippet.masks = entry->masks;
            }
            snippet.window = read->window;
            snippet.frame = read->frame;
            snippet.readable = read->readable;
            snippet.image_size = read->dims;
            snippet.raw = std::move(read->raw);
            snippet.nodata = read->nodata;
            snippet.shown = apply_adjust(false);
            masks_.show(&snippet);
            session_.touch();
        });
    });
}

std::optional<raster::RgbImage> SnippetEditor::apply_adjust(bool tell_masks) {
    if (!shown_.source) {
        shown_.picture.clear();
        return std::nullopt;
    }
    raster::RgbImage adjusted =
        view::apply_display_adjust(*shown_.source, brightness_, contrast_);
    shown_.picture.set_rgb(adjusted.width, adjusted.height, adjusted.rgb.data(),
                           false);
    // The Wand judges by the snippet as it is shown.
    if (tell_masks) masks_.set_shown_pixels(adjusted);
    return adjusted;
}

bool SnippetEditor::context_on() const {
    return context_ && view::context_room(snippet_size_);
}

int SnippetEditor::context_factor() const {
    return context_on() ? context_factor_ : 1;
}

void SnippetEditor::set_snippet_size(int size) {
    size = std::max(view::kSnippetSizeMin, std::min(view::kSnippetSizeMax, size));
    if (size == snippet_size_) return;
    snippet_size_ = size;
    // Another window to look at: it starts fitted.
    view_.reset_zoom();
    show_entry(strip_.current_entry());
}

void SnippetEditor::set_context(bool on) {
    if (!view::context_room(snippet_size_)) return;
    if (on == context_) return;
    context_ = on;
    view_.reset_zoom();
    show_entry(strip_.current_entry());
}

void SnippetEditor::set_context_factor(int factor) {
    if (std::find(view::kContextFactors.begin(), view::kContextFactors.end(),
                  factor) == view::kContextFactors.end()) {
        return;
    }
    if (factor == context_factor_) return;
    context_factor_ = factor;
    // The factor alone changes nothing while the context is off.
    if (context_on()) {
        view_.reset_zoom();
        show_entry(strip_.current_entry());
    }
}

void SnippetEditor::move_label_to(double x, double y) {
    // The Move tool's click, in the snippet's pixels: where on its own
    // image the label belongs.
    if (shown_.id == 0 || shown_.unreadable || !view_.focus()) return;
    session_.move_label_in_image(shown_.id, shown_.window.x + x,
                                 shown_.window.y + y);
    // Not own_edit: the list follows, and the snippet is read again
    // around the label's new place.
}

// -- what it does --------------------------------------------------------------------------------

void SnippetEditor::set_view(bool single) {
    single_ = single;
    grid_.set_active(!single);
    strip_.current_in_hand = single;
    show_class();
}

bool SnippetEditor::tool_enabled(const Tool& tool) const {
    if (tool.owner == nullptr) return true;
    const auto found = sections_shown_.find(tool.owner);
    return found != sections_shown_.end() && found->second;
}

void SnippetEditor::set_tool(const std::string& tool) {
    tool_ = tool;
    masks_.set_tool(tool);
    pan_from_.reset();
    line_start_.reset();
}

std::vector<std::string> SnippetEditor::sections_on() const {
    std::vector<std::string> on;
    for (const SectionName& section : kSections) {
        const auto found = sections_shown_.find(section.key);
        if (found != sections_shown_.end() && found->second) on.push_back(section.key);
    }
    return on;
}

void SnippetEditor::apply_sections() {
    const std::vector<std::string> on = sections_on();
    std::vector<const view::Worklist*> worklists;
    for (const std::string& key : on) {
        if (const view::Worklist* worklist = view::worklist_of(key)) {
            worklists.push_back(worklist);
        }
    }
    strip_.set_worklists(worklists);
    const auto shown = [&on](const char* key) {
        return std::find(on.begin(), on.end(), key) != on.end();
    };
    grid_.set_orientation_shown(shown("orientation"));
    grid_.set_review_shown(shown("review"));
    sections_.size.shown = shown("size");
    masks_.set_section_shown(shown("masks"));
    // Each tool goes with its section; with the one in hand gone, the
    // first section tool left - never Move label unasked.
    const Tool* in_hand = nullptr;
    for (const Tool& tool : tools()) {
        if (tool_ == tool.id) in_hand = &tool;
    }
    if (in_hand == nullptr || !tool_enabled(*in_hand)) {
        std::string next = kToolNone;
        for (const Tool& tool : tools()) {
            if (tool.owner != nullptr && tool_enabled(tool)) {
                next = tool.id;
                break;
            }
        }
        set_tool(next);
    }
}

void SnippetEditor::show_class() {
    const view::SnippetEntry* entry = strip_.current_entry();
    if (!class_typing_) class_text_ = entry != nullptr ? entry->class_name : "";
}

void SnippetEditor::change_class(const std::string& typed) {
    const std::string name = python_strip(typed);
    const view::SnippetEntry* entry = strip_.current_entry();
    if (entry == nullptr || name.empty() || name == entry->class_name) return;
    const LabelId id = entry->label_id;
    // Taken out of a list of one class, the next snippet is the one to see.
    const auto shown = strip_.shown_class();
    if (shown && *shown != name) strip_.cycle(1);
    session_.set_label_class(id, name, class_linked_);
}

void SnippetEditor::class_at(int index) {
    if (index >= 0 && index < static_cast<int>(classes_.size())) {
        change_class(classes_[static_cast<size_t>(index)]);
    }
}

void SnippetEditor::pick_linked(LabelId id) {
    // The row shows the whole object, but the list may not: it is switched
    // to show it - the object, then All - only as far as needed.
    if (strip_.select(id)) return;
    const view::SnippetEntry* entry = strip_.entry(id);
    if (entry == nullptr) return;
    if (!strip_.in_class(*entry)) strip_.show_object(entry->object_id);
    entry = strip_.entry(id);
    if (entry != nullptr && !strip_.matches(*entry)) {
        strip_.set_filter_mode(view::SnippetStrip::kFilterAll);
    }
    strip_.select(id);
}

void SnippetEditor::show_on_map(std::optional<LabelId> id) {
    if (!id) {
        const view::SnippetEntry* entry = strip_.current_entry();
        if (entry == nullptr || !single_) return;
        id = entry->label_id;
    }
    grid_.flush_review();
    if (on_show_on_map) on_show_on_map(*id);
}

void SnippetEditor::object_cycle(LabelId id) {
    grid_.flush_review();
    if (on_object_cycle) on_object_cycle(id);
}

void SnippetEditor::request_save() {
    grid_.flush_review();
    if (on_save) on_save();
}

// -- settings ----------------------------------------------------------------------------------------

void SnippetEditor::restore_settings() {
    set_view(static_cast<int>(settings_.number(kViewKey, 0.0)) != 1);
    strip_width_ = static_cast<float>(
        std::max(120.0, settings_.number(kStripWidthKey, 260.0)));
    column_width_ = static_cast<float>(
        std::max(190.0, settings_.number(kColumnWidthKey, 260.0)));
    const std::vector<std::string> off =
        split_commas(settings_.text(kSectionsOffKey, ""));
    for (const SectionName& section : kSections) {
        sections_shown_[section.key] =
            std::find(off.begin(), off.end(), section.key) == off.end();
    }
    // Not Move label: a tool that moves a label at a click is one to pick
    // up on purpose, not to find in hand the next morning.
    const std::string tool = settings_.text(kToolKey, kToolPaint);
    bool known = false;
    for (const Tool& each : tools()) known = known || tool == each.id;
    set_tool(known && tool != kToolMove ? tool : kToolPaint);
    class_linked_ = settings_.flag(kClassLinkedKey, true);
    strip_.set_one_per_object(settings_.flag(kOnePerObjectKey, false));
    context_ = settings_.flag(kContextKey, false);
    const int factor = static_cast<int>(
        settings_.number(kContextFactorKey, view::kDefaultContextFactor));
    context_factor_ = std::find(view::kContextFactors.begin(),
                                view::kContextFactors.end(),
                                factor) != view::kContextFactors.end()
                          ? factor
                          : view::kDefaultContextFactor;
    point_shown_ = settings_.flag(kPointKey, true);
    masks_.restore_settings(settings_);
    sections_.size.share_with_linked = settings_.flag(kSizeLinkedKey, false);
    sections_.confidence.advance = settings_.flag(kAdvanceRatingKey, false);
    apply_sections();
    // After the sections: Review mode needs the Review section on.
    grid_.set_mode(settings_.text(kGridModeKey, ""));
}

void SnippetEditor::save_settings() {
    if (for_picture_) return;       // a picture's settings are nobody's
    settings_.set_number(kViewKey, single_ ? 0 : 1);
    settings_.set_number(kStripWidthKey, std::round(strip_width_));
    settings_.set_number(kColumnWidthKey, std::round(column_width_));
    std::string off;
    for (const SectionName& section : kSections) {
        if (sections_shown_[section.key]) continue;
        if (!off.empty()) off += ",";
        off += section.key;
    }
    settings_.set_text(kSectionsOffKey, off);
    settings_.set_text(kToolKey, tool_);
    settings_.set_text(kGridModeKey, grid_.mode());
    settings_.set_flag(kClassLinkedKey, class_linked_);
    settings_.set_flag(kOnePerObjectKey, strip_.one_per_object());
    settings_.set_flag(kContextKey, context_);
    settings_.set_number(kContextFactorKey, context_factor_);
    settings_.set_flag(kPointKey, point_shown_);
    masks_.save_settings(settings_);
    settings_.set_flag(kAdvanceRatingKey, sections_.confidence.advance);
}

// -- pictures ------------------------------------------------------------------------------------------

unsigned SnippetEditor::texture_of(const raster::Picture& picture) {
    return textures_.texture_of(picture);
}

void SnippetEditor::request_thumbnail(LabelId id) {
    if (!thumb_asked_.insert(id).second) return;
    const view::SnippetEntry* entry = strip_.entry(id);
    if (entry == nullptr) return;
    thumbs_.request(static_cast<raster::SnippetKey>(id), entry->image_path,
                    entry->pixel_x, entry->pixel_y, kThumbPx,
                    display_for(*entry));
}

void SnippetEditor::request_cells() {
    const std::vector<LabelId>& cells = grid_.cells();
    if (cells == cells_asked_) return;
    cells_asked_ = cells;
    cells_.cancel_all();
    // A cell still on the page keeps its picture until the new one comes,
    // so the page does not blink at every refill.
    const std::set<LabelId> kept(cells.begin(), cells.end());
    std::erase_if(cell_pictures_,
                  [&](const auto& item) { return kept.count(item.first) == 0; });
    std::vector<raster::SnippetLoader::Item> items;
    for (LabelId id : cells) {
        const view::SnippetEntry* entry = strip_.entry(id);
        if (entry == nullptr) continue;
        items.push_back({static_cast<raster::SnippetKey>(id), entry->image_path,
                         entry->pixel_x, entry->pixel_y, display_for(*entry)});
    }
    cells_.request_many(items, view::SnippetGrid::kCellPx);
}

void SnippetEditor::take_pictures() {
    for (raster::SnippetDelivery& delivery : thumbs_.take_ready()) {
        const auto id = static_cast<LabelId>(delivery.key);
        if (thumb_asked_.count(id) == 0) continue;
        if (delivery.picture) thumb_pictures_[id] = std::move(delivery.picture);
    }
    for (raster::SnippetDelivery& delivery : cells_.take_ready()) {
        const auto id = static_cast<LabelId>(delivery.key);
        if (delivery.picture) cell_pictures_[id] = std::move(delivery.picture);
    }
    // The linked row's views: read again when the row says so.
    if (linked_.generation() != linked_generation_) {
        linked_generation_ = linked_.generation();
        for (LabelId id : linked_.ids()) {
            thumb_asked_.erase(id);
            thumb_pictures_.erase(id);
        }
    }
}

// -- the frame -----------------------------------------------------------------------------------------------

void SnippetEditor::frame() {
    if (!open_) return;
    follow();
    grid_.set_double_click_time(ImGui::GetIO().MouseDoubleClickTime);
    grid_.tick(ImGui::GetTime());
    take_pictures();

    // Worked out again only when what it speaks of can have changed: it
    // says when the work was saved, not what the time is now.
    const SaveKey key{session_.edit_serial(), session_.project_epoch(),
                      session_.has_unsaved_changes(),
                      session_.project_file().string()};
    if (!save_key_ || !(*save_key_ == key)) {
        save_key_ = key;
        if (save_state) {
            std::tie(save_text_, saved_) = save_state();
        }
    }

    const float em = ImGui::GetFontSize();
    const ImGuiViewport* main = ImGui::GetMainViewport();
    // Tall enough that the canvas keeps the Python canvas's 360 px with
    // the linked row showing (3.0.0: at em*50 it had ~290 px, and a
    // 448 px snippet scrolled).
    ImGui::SetNextWindowSize(
        ImVec2(std::min(em * 80.0f, main->Size.x * 0.95f),
               std::min(em * 57.0f, main->Size.y * 0.95f)),
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(main->GetCenter(), ImGuiCond_FirstUseEver,
                            ImVec2(0.5f, 0.5f));
    // Its own window on the desktop, never merged into the main one.
    ImGuiWindowClass own;
    own.ViewportFlagsOverrideSet = ImGuiViewportFlags_NoAutoMerge;
    ImGui::SetNextWindowClass(&own);
    if (raise_) {
        ImGui::SetNextWindowFocus();
        raise_ = false;
    }
    bool open = true;
    const bool shown = ImGui::Begin(
        kTitle, &open,
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const bool was_focused = focused_;
    focused_ = shown && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    // H held to look under the masks ends with the keyboard gone.
    if (was_focused && !focused_) masks_.set_peek(false);
    if (shown) {
        text_active_ = false;
        number_active_ = false;
        toolbar();
        const ImGuiStyle& style = ImGui::GetStyle();
        const float footer_height = ImGui::GetFrameHeightWithSpacing() * 2.2f;
        const float body_height =
            std::max(em * 10.0f, ImGui::GetContentRegionAvail().y - footer_height);
        const float total = ImGui::GetContentRegionAvail().x;
        const float handle = style.ItemSpacing.x;
        // The list beside the Single view; the Grid is a list of its own.
        if (single_) {
            strip_width_ = std::min(strip_width_, std::max(120.0f, total * 0.4f));
            strip_pane(strip_width_, body_height);
            ImGui::SameLine(0.0f, 0.0f);
            splitter("##strip_split", &strip_width_, 120.0f, total * 0.45f,
                     body_height, false);
            ImGui::SameLine(0.0f, 0.0f);
        }
        const float used = (single_ ? strip_width_ + handle : 0.0f) + column_width_ +
                           handle;
        const float middle = std::max(em * 10.0f, total - used);
        if (single_) {
            single_pane(middle, body_height);
        } else {
            grid_pane(middle, body_height);
        }
        ImGui::SameLine(0.0f, 0.0f);
        splitter("##column_split", &column_width_, 190.0f, total * 0.45f,
                 body_height, true);
        ImGui::SameLine(0.0f, 0.0f);
        section_column(column_width_, body_height);
        footer();
        keys();
    }
    ImGui::End();
    textures_.end_frame();
    if (!open) close();
}

// A handle between two panes, dragged sideways: ``size`` is the pane on
// its left (or, ``grows_left``, the one on its right).
bool SnippetEditor::splitter(const char* id, float* size, float lowest,
                             float highest, float height, bool grows_left) {
    const float width = ImGui::GetStyle().ItemSpacing.x;
    ImGui::InvisibleButton(id, ImVec2(width, height));
    const bool active = ImGui::IsItemActive();
    if (ImGui::IsItemHovered() || active) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    }
    if (active) {
        const float delta = ImGui::GetIO().MouseDelta.x;
        *size = std::max(lowest, std::min(std::max(lowest, highest),
                                          *size + (grows_left ? -delta : delta)));
    }
    return active;
}

// -- the toolbar --------------------------------------------------------------------------------------------

void SnippetEditor::toolbar() {
    const float em = ImGui::GetFontSize();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Class:");
    ImGui::SameLine();
    const auto& items = strip_.class_items();
    const int chosen = strip_.class_index();
    const char* preview =
        chosen >= 0 && chosen < static_cast<int>(items.size())
            ? items[static_cast<size_t>(chosen)].text.c_str()
            : "";
    ImGui::SetNextItemWidth(em * 16.0f);
    if (ImGui::BeginCombo("##class", preview, ImGuiComboFlags_HeightLarge)) {
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].separator) {
                ImGui::Separator();
                continue;
            }
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(items[i].text.c_str(),
                                  static_cast<int>(i) == chosen)) {
                strip_.choose_class(static_cast<int>(i));
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::TextUnformatted("Show:");
    ImGui::SameLine();
    const auto& filters = strip_.filter_texts();
    const int mode = strip_.filter_mode();
    ImGui::SetNextItemWidth(em * 14.0f);
    if (ImGui::BeginCombo("##show",
                          mode >= 0 && mode < static_cast<int>(filters.size())
                              ? filters[static_cast<size_t>(mode)].c_str()
                              : "")) {
        for (size_t i = 0; i < filters.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(filters[i].c_str(), static_cast<int>(i) == mode)) {
                strip_.set_filter_mode(static_cast<int>(i));
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (toggle_button("One per object", strip_.one_per_object())) {
        strip_.set_one_per_object(!strip_.one_per_object());
    }
    ImGui::SetItemTooltip(
        "List one snippet for each linked object (an unlinked label is an "
        "object of one): the view on the image the map is showing, else the "
        "one you last clicked in the linked row, else the lowest label id. "
        "An object keeps its place in the list whichever of its views is "
        "shown for it. Step down the list and the linked row below shows "
        "every view of the object - a quick check that each group holds what "
        "it should.\nA review mark (A, X, F) or a confidence rating given to a "
        "row reaches every view of its object, as one undo step, and the "
        "Grid's Change class takes every view of each picked object. "
        "Remembered.");
    ImGui::SameLine(0.0f, em);
    ImGui::TextUnformatted("View:");
    ImGui::SameLine();
    if (toggle_button("Single", single_)) set_view(true);
    ImGui::SetItemTooltip(
        "One snippet at a time, zoomable - for masks, orientation and\n"
        "rating. Space / Ctrl+Space step through the list.");
    ImGui::SameLine();
    if (toggle_button("Grid", !single_)) set_view(false);
    ImGui::SetItemTooltip(
        "A page of snippets at once - for orienting them quickly, or\n"
        "reviewing a page at a time.\nDouble-click one to open it in the "
        "Single view.");
    ImGui::SameLine(0.0f, em);
    ImGui::BeginDisabled(strip_.current_entry() == nullptr || !single_);
    if (ImGui::Button("Show on Map (J)")) show_on_map();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(
        "Show the snippet in hand on the map: its image is loaded and ticked, "
        "the view is centred on the label, and the main window comes to the "
        "front. This window stays open.\nAlso a right-click on a snippet in "
        "the list or the linked row. (key J, in the Single view)");
}

// -- the list ----------------------------------------------------------------------------------------------------

void SnippetEditor::strip_pane(float width, float height) {
    ImGui::BeginChild("##strip", ImVec2(width, height), ImGuiChildFlags_None);
    const std::string& message = strip_.message();
    const float message_height =
        message.empty() ? 0.0f
                        : ImGui::GetTextLineHeightWithSpacing() * 4.0f;
    ImGui::BeginChild("##rows",
                      ImVec2(0.0f, std::max(ImGui::GetFrameHeight(),
                                            ImGui::GetContentRegionAvail().y -
                                                message_height)),
                      ImGuiChildFlags_Borders);
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const float thumb = std::round(kThumbPx * unit);
    const float pad = ImGui::GetStyle().ItemSpacing.y;
    const float row_height = thumb + pad * 2.0f;
    const auto& rows = strip_.rows();
    const int current = strip_.current_row();
    if (scroll_to_current_ && current >= 0) {
        const float top = current * row_height;
        const float view = ImGui::GetWindowHeight();
        const float scroll = ImGui::GetScrollY();
        if (top < scroll) {
            ImGui::SetScrollY(top);
        } else if (top + row_height > scroll + view) {
            ImGui::SetScrollY(top + row_height - view);
        }
    }
    scroll_to_current_ = false;
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()), row_height);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const LabelId id = rows[static_cast<size_t>(row)];
            ImGui::PushID(static_cast<int>(id));
            const ImVec2 corner = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable("##row", row == current,
                                  ImGuiSelectableFlags_None,
                                  ImVec2(0.0f, row_height - pad))) {
                strip_.set_current_row(row);
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                menu_for_ = id;
                menu_fresh_ = true;
            }
            request_thumbnail(id);
            const auto found = thumb_pictures_.find(id);
            const ImVec2 at(corner.x + pad, corner.y);
            draw->AddRectFilled(at, ImVec2(at.x + thumb, at.y + thumb),
                                kCanvasGround);
            if (found != thumb_pictures_.end() && found->second) {
                const raster::RgbImage& picture = *found->second;
                const float scale =
                    thumb / static_cast<float>(std::max(picture.width, picture.height));
                const ImVec2 size(picture.width * scale, picture.height * scale);
                const ImVec2 from(at.x + (thumb - size.x) / 2.0f,
                                  at.y + (thumb - size.y) / 2.0f);
                draw->AddImage(ImTextureRef(static_cast<ImTextureID>(
                                   texture_of(found->second))),
                               from, ImVec2(from.x + size.x, from.y + size.y));
            }
            const std::string caption = strip_.caption(id);
            draw->PushClipRect(ImVec2(at.x + thumb + pad, at.y),
                               ImVec2(corner.x + ImGui::GetContentRegionAvail().x,
                                      at.y + thumb),
                               true);
            draw->AddText(ImVec2(at.x + thumb + pad * 2.0f, at.y + pad),
                          ImGui::GetColorU32(ImGuiCol_Text), caption.c_str());
            draw->PopClipRect();
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    if (!message.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(message.c_str());
        ImGui::PopTextWrapPos();
    }
    if (menu_for_) map_menu(*menu_for_);
    ImGui::EndChild();
}

// Right-click on a snippet in the list or the linked row.
void SnippetEditor::map_menu(LabelId id) {
    if (menu_fresh_) {
        ImGui::OpenPopup("##snippet_menu");
        menu_fresh_ = false;
    }
    if (ImGui::BeginPopup("##snippet_menu")) {
        if (ImGui::MenuItem("Show on Map")) show_on_map(id);
        const view::SnippetEntry* entry = strip_.entry(id);
        if (entry != nullptr && entry->linked &&
            ImGui::MenuItem("Cycle Object on Map")) {
            object_cycle(id);
        }
        ImGui::EndPopup();
    } else {
        menu_for_.reset();
    }
}

// -- the Single view -------------------------------------------------------------------------------------------

void SnippetEditor::single_pane(float width, float height) {
    ImGui::BeginChild("##single", ImVec2(width, height), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    tool_row();
    view_row();
    // What the tool in hand does, then what every tool shares: three
    // lines' room kept, so a longer hint does not move the snippet.
    std::string hint = kNoToolHint;
    for (const Tool& tool : tools()) {
        if (tool_ == tool.id) {
            hint = tool.tip;
            std::replace(hint.begin(), hint.end(), '\n', ' ');
        }
    }
    hint += kToolSuffix;
    const float hint_height = ImGui::GetTextLineHeightWithSpacing() * 3.0f;
    ImGui::BeginChild("##hint", ImVec2(0.0f, hint_height), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", hint.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const float row_height =
        linked_.visible()
            ? std::round((kThumbPx + 78) * unit) + ImGui::GetFrameHeightWithSpacing() * 2.0f
            : 0.0f;
    const float canvas_height =
        std::max(ImGui::GetFontSize() * 8.0f,
                 ImGui::GetContentRegionAvail().y - row_height);
    canvas_area(ImGui::GetContentRegionAvail().x, canvas_height);
    if (linked_.visible()) linked_row_pane(ImGui::GetContentRegionAvail().x);
    ImGui::EndChild();
}

void SnippetEditor::tool_row() {
    const float em = ImGui::GetFontSize();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Tool:");
    for (const Tool& tool : tools()) {
        const std::string label = std::string(tool.text) + " (" + tool.letter + ")";
        flow(button_width(label.c_str()));
        if (toggle_button(label.c_str(), tool_ == tool.id, tool_enabled(tool))) {
            set_tool(tool.id);
        }
        ImGui::SetItemTooltip("%s\n(key %c)", tool.tip, tool.letter);
    }
    flow(labelled_width("Brush:", em * 6.0f), em);
    ImGui::TextUnformatted("Brush:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 6.0f);
    int brush = masks_.brush();
    if (ImGui::InputInt("##brush", &brush)) {
        masks_.set_brush(std::max(view::kBrushMinPx, std::min(view::kBrushMaxPx, brush)));
    }
    number_active_ = number_active_ || ImGui::IsItemActive();
    ImGui::SetItemTooltip("Brush diameter in source pixels ([ smaller, ] larger).");
    flow(labelled_width("Tolerance:", em * 6.0f));
    ImGui::TextUnformatted("Tolerance:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 6.0f);
    int tolerance = masks_.tolerance();
    if (ImGui::InputInt("##tolerance", &tolerance)) {
        masks_.set_tolerance(std::max(0, std::min(255, tolerance)));
    }
    number_active_ = number_active_ || ImGui::IsItemActive();
    ImGui::SetItemTooltip(
        "The Wand's: how far a pixel may differ from the one clicked\nand "
        "still be taken - in display levels (0-255), on the\nsnippet as it is "
        "shown, brightness and contrast included.\nDragging the wand right or "
        "left changes it.");
}

void SnippetEditor::view_row() {
    const float em = ImGui::GetFontSize();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Snippet:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 7.0f);
    // Taken once the box is left (Enter, a click away) or a step button
    // let go: not "3" and "30" on the way to "300".
    if (!size_active_) size_edit_ = snippet_size_;
    ImGui::InputInt("##size", &size_edit_, view::kSnippetSizeStep,
                    view::kSnippetSizeStep * 4);
    size_active_ = ImGui::IsItemActive();
    if (!size_active_ && size_edit_ != snippet_size_) {
        set_snippet_size(size_edit_);
        size_edit_ = snippet_size_;
    }
    number_active_ = number_active_ || size_active_;
    ImGui::SetItemTooltip(
        "Snippet size in SOURCE pixels around the label. Masks are\nanchored "
        "to the imagery, so changing size only changes the\nwindow you paint "
        "in - existing masks stay where they are,\nincluding any part outside "
        "the current view.");
    const bool room = view::context_room(snippet_size_);
    flow(button_width("Context (C)"));
    if (toggle_button("Context (C)", context_ && room, room)) set_context(!context_);
    ImGui::SetItemTooltip(
        "Show a larger window of the image around the snippet - the\nsnippet's "
        "own frame outlined, the surround dimmed. For\nlooking: the tools, the "
        "label point and the readout stay on\nthe snippet. Single view only. "
        "(key C)\nThe window is at most %d px: a 1024 px snippet gets 2x, and "
        "above that there is no room, so this is off.",
        view::kContextMaxPx);
    flow(em * 3.5f);
    ImGui::SetNextItemWidth(em * 3.5f);
    ImGui::BeginDisabled(!room);
    const std::string factor_text = std::to_string(context_factor_) + "x";
    if (ImGui::BeginCombo("##factor", factor_text.c_str())) {
        for (int factor : view::kContextFactors) {
            const std::string text = std::to_string(factor) + "x";
            if (ImGui::Selectable(text.c_str(), factor == context_factor_)) {
                set_context_factor(factor);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(
        "How much of the image the context window takes in, as a\nmultiple of "
        "the snippet size (at most %d px in all).",
        view::kContextMaxPx);
    flow(labelled_width("Bright:", em * 5.5f), em);
    ImGui::TextUnformatted("Bright:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 5.5f);
    if (ImGui::SliderInt("##bright", &brightness_, -100, 100, "")) apply_adjust();
    ImGui::SetItemTooltip(
        "Brightens the VIEW only. Masks and the object/background\nstatistics "
        "come from the raw imagery and do not change.");
    flow(labelled_width("Contrast:", em * 5.5f));
    ImGui::TextUnformatted("Contrast:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 5.5f);
    if (ImGui::SliderInt("##contrast", &contrast_, -100, 100, "")) apply_adjust();
    ImGui::SetItemTooltip(
        "Stretches the VIEW around mid-grey. Masks and the\nobject/background "
        "statistics do not change.");
    flow(button_width("Reset"));
    if (ImGui::Button("Reset")) {
        brightness_ = 0;
        contrast_ = 0;
        apply_adjust();
    }
    ImGui::SetItemTooltip("Back to the imagery as it is.");
    const std::string zoom = zoom_text(view_.scale());
    flow(labelled_width(zoom.c_str(), button_width("Fit")), em);
    ImGui::TextUnformatted(zoom.c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(!view_.zoom_kept());
    if (ImGui::Button("Fit")) view_.reset_zoom();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(
        "A zoom you set with the wheel is kept from snippet to\nsnippet. Fit "
        "goes back to the whole snippet, here and on\nthe ones that follow.");
    flow(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x +
         text_width("Label point"));
    ImGui::Checkbox("Label point", &point_shown_);
    ImGui::SetItemTooltip(
        "Mark where the label itself is on the snippet, whatever\ntool is in "
        "hand. Untick it to see the snippet bare - for\nrating a run of them, "
        "say. The Move label tool puts the\npoint somewhere else, shown or "
        "not.");
}

void SnippetEditor::canvas_area(float width, float height) {
    const float bar = ImGui::GetStyle().ScrollbarSize;
    ImGui::BeginChild("##canvas", ImVec2(width, height), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    const ImVec2 room = ImGui::GetContentRegionAvail();
    // The viewport, and room kept for the scroll bars, which are always
    // there: the viewport keeps its size whatever the zoom.
    const int view_w = std::max(1, static_cast<int>(room.x - bar));
    const int view_h = std::max(1, static_cast<int>(room.y - bar));
    view_.set_viewport(view_w, view_h);
    viewport_corner_ = corner;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 view_end(corner.x + view_w, corner.y + view_h);
    draw->PushClipRect(corner, view_end, true);
    const ImVec2 origin(corner.x + view_.canvas_x(), corner.y + view_.canvas_y());
    const ImVec2 far(origin.x + view_.canvas_width(),
                     origin.y + view_.canvas_height());
    draw->AddRectFilled(origin, far, kCanvasGround);
    if (shown_.picture) {
        draw->AddImage(ImTextureRef(static_cast<ImTextureID>(shown_.picture.texture())),
                       origin, far);
    }
    const float scale = static_cast<float>(view_.scale());
    draw_masks(draw, origin, scale);
    if (const auto& frame = view_.frame()) {
        // The surround dimmed and the snippet's own frame outlined.
        const ImVec2 a(origin.x + frame->x * scale, origin.y + frame->y * scale);
        const ImVec2 b(a.x + frame->width * scale, a.y + frame->height * scale);
        draw->AddRectFilled(origin, ImVec2(far.x, a.y), kSurroundShade);
        draw->AddRectFilled(ImVec2(origin.x, b.y), far, kSurroundShade);
        draw->AddRectFilled(ImVec2(origin.x, a.y), ImVec2(a.x, b.y), kSurroundShade);
        draw->AddRectFilled(ImVec2(b.x, a.y), ImVec2(far.x, b.y), kSurroundShade);
        draw->AddRect(a, b, kFrameLine, 0.0f, 0, 2.0f);
    }
    draw_polygon(draw, origin, scale);
    canvas_overlays(draw, origin, scale);
    if (point_shown_ && view_.focus()) {
        // A ring and four ticks, open in the middle: dark under light, to
        // read on any imagery.
        const ImVec2 at(origin.x + static_cast<float>(view_.focus()->first) * scale,
                        origin.y + static_cast<float>(view_.focus()->second) * scale);
        const std::pair<ImU32, float> passes[] = {
            {IM_COL32(0, 0, 0, 200), 3.0f}, {IM_COL32(255, 255, 255, 235), 1.0f}};
        const float r = static_cast<float>(kPointRingPx);
        for (const auto& [colour, thickness] : passes) {
            draw->AddCircle(at, r, colour, 0, thickness);
            const ImVec2 ticks[4] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (const ImVec2& tick : ticks) {
                draw->AddLine(ImVec2(at.x + tick.x * r, at.y + tick.y * r),
                              ImVec2(at.x + tick.x * (r + 5), at.y + tick.y * (r + 5)),
                              colour, thickness);
            }
        }
    }
    if (shown_.reading && !shown_.picture) {
        draw->AddText(ImVec2(corner.x + 8.0f, corner.y + 8.0f),
                      ImGui::GetColorU32(ImGuiCol_TextDisabled), "Reading...");
    } else if (shown_.id != 0 && shown_.unreadable) {
        draw->AddText(ImVec2(corner.x + 8.0f, corner.y + 8.0f),
                      ImGui::GetColorU32(ImGuiCol_Text),
                      "The image could not be read.");
    }
    draw->PopClipRect();

    // The input: the whole viewport is one button.
    ImGui::SetCursorScreenPos(corner);
    ImGui::InvisibleButton("##surface", ImVec2(static_cast<float>(view_w),
                                               static_cast<float>(view_h)),
                           ImGuiButtonFlags_MouseButtonLeft |
                               ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const ImGuiIO& io = ImGui::GetIO();
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 mouse = io.MousePos;
    const double cx = std::floor(mouse.x - origin.x);
    const double cy = std::floor(mouse.y - origin.y);
    // The canvas itself, not the ground round a small one.
    const bool on_canvas = hovered && cx >= 0.0 && cy >= 0.0 &&
                           cx < view_.canvas_width() && cy < view_.canvas_height();
    if (on_canvas && io.MouseWheel != 0.0f) {
        view_.wheel(io.MouseWheel > 0.0f,
                    {static_cast<int>(cx), static_cast<int>(cy)});
    }
    // Shift+left-drag pans, and a middle drag.
    if (hovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ||
                    (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && io.KeyShift))) {
        pan_from_ = mouse;
    } else if (on_canvas && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
               tool_ == kToolMove && view_.in_frame(cx, cy)) {
        // The Move tool: where the label belongs.
        const auto [x, y] = view_.to_snippet(cx, cy);
        move_label_to(x, y);
    }
    // Orient and Measure: a line from a left drag, gone at a right-click.
    // Only over the snippet in hand as read - not the last one's picture,
    // still up while the next is read.
    const std::optional<LabelId> in_hand = sections_.orientation.in_hand();
    const bool ready = !shown_.reading && in_hand && *in_hand == shown_.id;
    const bool line_tool = tool_ == kToolOrient || tool_ == kToolMeasure;
    if (line_tool && ready && on_canvas && !pan_from_ && !line_start_) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyShift &&
            view_.in_frame(cx, cy)) {
            line_start_ = line_now_ = ImVec2(static_cast<float>(cx), static_cast<float>(cy));
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            if (tool_ == kToolMeasure) {
                sections_.size.clear();
            } else {
                sections_.orientation.clear_in_hand();
            }
        }
    }
    mask_pointer(on_canvas, ready, origin, view_.scale());
    if (line_start_ && !ready) line_start_.reset();
    if (line_start_) {
        const double s = view_.scale();
        const ImVec2 start = *line_start_;
        const ImVec2 now(std::floor(mouse.x - origin.x), std::floor(mouse.y - origin.y));
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (now.x != line_now_.x || now.y != line_now_.y) {
                line_now_ = now;
                if (tool_ == kToolMeasure) {
                    sections_.size.line_moved(start.x / s, start.y / s, now.x / s, now.y / s);
                }
            }
        } else {
            // Let go: a line long enough on the screen to be one.
            line_start_.reset();
            if (std::hypot(now.x - start.x, now.y - start.y) >= kMinDragPx) {
                if (tool_ == kToolMeasure) {
                    sections_.size.line_drawn(start.x / s, start.y / s, now.x / s, now.y / s);
                } else {
                    sections_.orientation.single_line(start.x / s, start.y / s, now.x / s,
                                                      now.y / s, window_corner());
                }
            }
        }
    }
    if (pan_from_) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
            ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
            const ImVec2 delta(mouse.x - pan_from_->x, mouse.y - pan_from_->y);
            if (delta.x != 0.0f || delta.y != 0.0f) {
                view_.pan(static_cast<int>(delta.x), static_cast<int>(delta.y));
                pan_from_ = ImVec2(pan_from_->x + static_cast<int>(delta.x),
                                   pan_from_->y + static_cast<int>(delta.y));
            }
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        } else {
            pan_from_.reset();
        }
    }

    // The scroll bars: dragged, they place the view.
    const auto scroll_bar = [&](int axis) {
        const int most = axis == 0 ? view_.scroll_max_x() : view_.scroll_max_y();
        const float length = axis == 0 ? static_cast<float>(view_w)
                                       : static_cast<float>(view_h);
        const float content = axis == 0 ? static_cast<float>(view_.canvas_width())
                                        : static_cast<float>(view_.canvas_height());
        const ImVec2 at = axis == 0 ? ImVec2(corner.x, view_end.y)
                                    : ImVec2(view_end.x, corner.y);
        const ImVec2 size = axis == 0 ? ImVec2(length, bar) : ImVec2(bar, length);
        draw->AddRectFilled(at, add(at, size), ImGui::GetColorU32(ImGuiCol_ScrollbarBg));
        if (most <= 0) return;
        const float grab = std::max(bar, length * length / std::max(length, content));
        const int value = axis == 0 ? view_.scroll_x() : view_.scroll_y();
        const float offset = (length - grab) * static_cast<float>(value) / most;
        ImGui::SetCursorScreenPos(at);
        ImGui::InvisibleButton(axis == 0 ? "##hbar" : "##vbar", size);
        const bool active = ImGui::IsItemActive();
        const ImVec2 grab_at = axis == 0 ? ImVec2(at.x + offset, at.y)
                                         : ImVec2(at.x, at.y + offset);
        const ImVec2 grab_size = axis == 0 ? ImVec2(grab, bar) : ImVec2(bar, grab);
        draw->AddRectFilled(grab_at, add(grab_at, grab_size),
                            ImGui::GetColorU32(active ? ImGuiCol_ScrollbarGrabActive
                                                      : ImGuiCol_ScrollbarGrab),
                            ImGui::GetStyle().ScrollbarRounding);
        if (active) {
            const float delta = axis == 0 ? io.MouseDelta.x : io.MouseDelta.y;
            if (delta != 0.0f && length > grab) {
                const int moved = static_cast<int>(
                    std::lround(delta * most / (length - grab)));
                if (axis == 0) {
                    view_.scroll_to(view_.scroll_x() + moved, view_.scroll_y());
                } else {
                    view_.scroll_to(view_.scroll_x(), view_.scroll_y() + moved);
                }
            }
        }
    };
    scroll_bar(0);
    scroll_bar(1);
    ImGui::EndChild();
}

void SnippetEditor::mask_pointer(bool on_canvas, bool ready, ImVec2 origin,
                                 double scale) {
    // Every pointer event over the canvas goes to the masks' tools, in the
    // snippet's pixels (the canvas point over the scale), as the Python
    // canvas's own handlers have them; the model takes those of its own
    // tools. Pressed on the canvas, a button is followed until let go
    // wherever the pointer is, as Qt's grab follows it.
    const ImGuiIO& io = ImGui::GetIO();
    const auto pointer = [&](view::MaskButton button) {
        view::MaskPointer at;
        at.x = std::floor(io.MousePos.x - origin.x) / scale;
        at.y = std::floor(io.MousePos.y - origin.y) / scale;
        at.scale = scale;
        at.button = button;
        at.shift = io.KeyShift;
        return at;
    };
    constexpr std::pair<ImGuiMouseButton, view::MaskButton> kButtons[] = {
        {ImGuiMouseButton_Left, view::MaskButton::Left},
        {ImGuiMouseButton_Right, view::MaskButton::Right},
        {ImGuiMouseButton_Middle, view::MaskButton::Middle}};
    // A press on the snippet in hand as read, not on the last one's
    // picture still up while the next is read.
    for (const auto& [imgui, button] : kButtons) {
        if (!on_canvas || !ready || !ImGui::IsMouseClicked(imgui)) continue;
        mask_held_[static_cast<size_t>(imgui)] = true;
        if (ImGui::IsMouseDoubleClicked(imgui)) {
            masks_.double_click(pointer(button));
        } else {
            masks_.press(pointer(button));
        }
    }
    const bool held = mask_held_[0] || mask_held_[1] || mask_held_[2];
    if ((on_canvas || held) && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
        masks_.move(pointer(view::MaskButton::None));
    }
    for (const auto& [imgui, button] : kButtons) {
        bool& down = mask_held_[static_cast<size_t>(imgui)];
        if (down && !ImGui::IsMouseDown(imgui)) {
            down = false;
            masks_.release(pointer(button));
        }
    }
    const bool still_held = mask_held_[0] || mask_held_[1] || mask_held_[2];
    if (mask_over_ && !on_canvas && !still_held) masks_.left();
    mask_over_ = on_canvas || still_held;
    // No tool takes on an image that could not be read.
    if (on_canvas && masks_.read_only() &&
        (tool_ == view::kMaskToolPaint || tool_ == view::kMaskToolPolygon ||
         tool_ == view::kMaskToolWand)) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_NotAllowed);
    }
}

void SnippetEditor::draw_masks(ImDrawList* draw, ImVec2 origin, float scale) {
    // The masks and the Wand's preview, one picture over the window, its
    // pixels squares: made again only when it changes.
    const raster::Window& window = masks_.window();
    if (masks_.current() && window.width > 0 && window.height > 0) {
        if (masks_.revision() != mask_revision_) {
            mask_revision_ = masks_.revision();
            const std::vector<std::uint8_t> rgba = masks_.overlay_rgba();
            if (rgba.size() == static_cast<size_t>(window.width) * window.height * 4) {
                mask_overlay_.set_rgba(window.width, window.height, rgba.data(), false);
            } else {
                mask_overlay_.clear();
            }
        }
        if (mask_overlay_) {
            draw->AddImage(ImTextureRef(static_cast<ImTextureID>(mask_overlay_.texture())),
                           origin,
                           ImVec2(origin.x + static_cast<float>(window.width) * scale,
                                  origin.y + static_cast<float>(window.height) * scale));
        }
    } else if (mask_overlay_) {
        mask_overlay_.clear();
        mask_revision_ = ~std::uint64_t{0};
    }
    // The exact pixels the next stamp of the brush would paint: a dark
    // line under a light one, to read on any imagery.
    const std::vector<view::MaskSegment> outline = masks_.brush_outline();
    if (outline.empty()) return;
    const std::pair<ImU32, float> passes[] = {
        {IM_COL32(0, 0, 0, 200), 3.0f}, {IM_COL32(255, 255, 255, 230), 1.0f}};
    for (const auto& [colour, thickness] : passes) {
        for (const view::MaskSegment& line : outline) {
            draw->AddLine(ImVec2(origin.x + static_cast<float>(line.x1) * scale,
                                 origin.y + static_cast<float>(line.y1) * scale),
                          ImVec2(origin.x + static_cast<float>(line.x2) * scale,
                                 origin.y + static_cast<float>(line.y2) * scale),
                          colour, thickness);
        }
    }
}

void SnippetEditor::draw_polygon(ImDrawList* draw, ImVec2 origin, float scale) {
    // The shape so far, out to the pointer: filled faintly with the colour
    // it will be painted in (dark for a cut), crossing lines as Qt's
    // odd-even rule fills them; its corners marked; and with three corners
    // a ring round the first, where a click closes it.
    if (!masks_.has_polygon()) return;
    const auto at = [&](const PolygonPoint& point) {
        return ImVec2(origin.x + static_cast<float>(point.x) * scale,
                      origin.y + static_cast<float>(point.y) * scale);
    };
    std::vector<ImVec2> trail;
    for (const PolygonPoint& corner : masks_.polygon()) trail.push_back(at(corner));
    const size_t corners = trail.size();
    if (masks_.polygon_cursor()) trail.push_back(at(*masks_.polygon_cursor()));
    if (trail.size() >= 3) {
        const std::array<std::uint8_t, 4> fill = masks_.polygon_fill();
        const ImU32 colour = IM_COL32(fill[0], fill[1], fill[2], fill[3]);
        float top = trail[0].y;
        float bottom = trail[0].y;
        for (const ImVec2& point : trail) {
            top = std::min(top, point.y);
            bottom = std::max(bottom, point.y);
        }
        // Row by row on the screen, through each row's middle.
        const ImVec2 clip_min = draw->GetClipRectMin();
        const ImVec2 clip_max = draw->GetClipRectMax();
        const int first = static_cast<int>(std::floor(std::max(top, clip_min.y)));
        const int last = static_cast<int>(std::ceil(std::min(bottom, clip_max.y)));
        std::vector<float> crossings;
        for (int row = first; row < last; ++row) {
            const float y = static_cast<float>(row) + 0.5f;
            crossings.clear();
            for (size_t i = 0; i < trail.size(); ++i) {
                const ImVec2& a = trail[i];
                const ImVec2& b = trail[(i + 1) % trail.size()];
                if ((a.y <= y) != (b.y <= y)) {
                    crossings.push_back(a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y));
                }
            }
            std::sort(crossings.begin(), crossings.end());
            for (size_t i = 0; i + 1 < crossings.size(); i += 2) {
                draw->AddRectFilled(ImVec2(crossings[i], static_cast<float>(row)),
                                    ImVec2(crossings[i + 1], static_cast<float>(row + 1)),
                                    colour);
            }
        }
    }
    const std::pair<ImU32, float> passes[] = {
        {IM_COL32(0, 0, 0, 200), 3.0f}, {IM_COL32(255, 255, 255, 235), 1.0f}};
    for (const auto& [colour, thickness] : passes) {
        draw->AddPolyline(trail.data(), static_cast<int>(trail.size()), colour,
                          ImDrawFlags_None, thickness);
        for (size_t i = 0; i < corners; ++i) {
            const ImVec2 corner(std::floor(trail[i].x), std::floor(trail[i].y));
            draw->AddRect(ImVec2(corner.x - 2.0f, corner.y - 2.0f),
                          ImVec2(corner.x + 2.0f, corner.y + 2.0f), colour, 0.0f, 0,
                          thickness);
        }
        if (corners >= 3) {
            draw->AddCircle(trail[0], static_cast<float>(view::kPolygonClosePx), colour, 0,
                            thickness);
        }
    }
}

void SnippetEditor::canvas_overlays(ImDrawList* draw, ImVec2 origin, float scale) {
    // Only over the snippet in hand as read (see canvas_area).
    const std::optional<LabelId> in_hand = sections_.orientation.in_hand();
    if (shown_.reading || !in_hand || *in_hand != shown_.id) return;
    const auto at = [&](double x, double y) {
        return ImVec2(origin.x + static_cast<float>(x) * scale,
                      origin.y + static_cast<float>(y) * scale);
    };
    // The lengths and widths measured this session, then a line being
    // drawn, or else the heading through the label's own pixel.
    for (const view::SizeSection::Line& line : sections_.size.lines()) {
        draw_measure(draw, at(line.sx, line.sy), at(line.ex, line.ey), line.caption);
    }
    if (line_start_) {
        const ImVec2 start(origin.x + line_start_->x, origin.y + line_start_->y);
        const ImVec2 now(origin.x + line_now_.x, origin.y + line_now_.y);
        if (tool_ == kToolMeasure) {
            draw_measure(draw, start, now, "");
        } else {
            draw_arrow(draw, start, now, kLinePreview);
        }
    } else if (const auto arrow =
                   sections_.orientation.arrow(window_corner(), section_on("orientation"))) {
        // A fixed length on the screen, through the label's pixel; the
        // minus because the angle's y grows up and the screen's down.
        const float half = static_cast<float>(view_.arrow_half_px());
        const ImVec2 centre = at(arrow->x, arrow->y);
        const float dx = static_cast<float>(std::cos(arrow->angle_rad)) * half;
        const float dy = -static_cast<float>(std::sin(arrow->angle_rad)) * half;
        draw_arrow(draw, ImVec2(centre.x - dx, centre.y - dy),
                   ImVec2(centre.x + dx, centre.y + dy),
                   arrow->derived ? kDerivedColour : kManualColour);
    }
}

void SnippetEditor::linked_row_pane(float width) {
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const float thumb = std::round(kThumbPx * unit);
    ImGui::TextUnformatted(linked_.title().c_str());
    // One "All as <class> (n)" per class while the views' classes differ,
    // and Unlink for the view in hand.
    bool first = true;
    for (const auto& [name, count] : linked_.class_buttons()) {
        if (!first) ImGui::SameLine();
        first = false;
        const std::string label = "All as " + name + " (" + std::to_string(count) + ")";
        if (ImGui::Button(label.c_str())) {
            session_.set_labels_class(linked_.ids(), name, "of the object");
        }
        ImGui::SetItemTooltip("Give every view of this object the class '%s' - "
                              "one undo step.",
                              name.c_str());
    }
    const float unlink_width = ImGui::CalcTextSize("Unlink this view").x +
                               ImGui::GetStyle().FramePadding.x * 2.0f;
    if (!first) ImGui::SameLine();
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x -
                        unlink_width;
    if (right > ImGui::GetCursorPosX()) {
        if (!first) ImGui::SameLine(right);
        else ImGui::SetCursorPosX(right);
    }
    ImGui::BeginDisabled(!linked_.current());
    if (ImGui::Button("Unlink this view") && linked_.current()) {
        // The row is there only for an object of two or more.
        session_.unlink_label(*linked_.current());
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(
        "Take the snippet in hand out of this object: it becomes a label of its "
        "own, keeping its class, as Unlink on the map does. One undo step.");
    const float item_width = thumb + 40.0f * unit;
    const float item_height = thumb + 70.0f * unit;
    ImGui::BeginChild("##linked", ImVec2(width, item_height + ImGui::GetStyle().ScrollbarSize),
                      ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    std::string badges;
    for (LabelId id : linked_.ids()) {
        const view::SnippetEntry* entry = strip_.entry(id);
        if (entry == nullptr) continue;
        ImGui::PushID(static_cast<int>(id));
        const ImVec2 corner = ImGui::GetCursorScreenPos();
        const bool in_hand = linked_.current() == id;
        if (ImGui::Selectable("##view", in_hand, ImGuiSelectableFlags_None,
                              ImVec2(item_width, item_height - 4.0f))) {
            pick_linked(id);
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            menu_for_ = id;
            menu_fresh_ = true;
        }
        request_thumbnail(id);
        const ImVec2 at(corner.x + (item_width - thumb) / 2.0f, corner.y);
        draw->AddRectFilled(at, ImVec2(at.x + thumb, at.y + thumb), kCanvasGround);
        const auto found = thumb_pictures_.find(id);
        if (found != thumb_pictures_.end() && found->second) {
            const raster::RgbImage& picture = *found->second;
            const float scale =
                thumb / static_cast<float>(std::max(picture.width, picture.height));
            const ImVec2 size(picture.width * scale, picture.height * scale);
            const ImVec2 from(at.x + (thumb - size.x) / 2.0f,
                              at.y + (thumb - size.y) / 2.0f);
            draw->AddImage(
                ImTextureRef(static_cast<ImTextureID>(texture_of(found->second))),
                from, ImVec2(from.x + size.x, from.y + size.y));
        }
        badges.clear();
        for (const view::Worklist* worklist : strip_.worklists()) {
            badges += worklist->badge(*entry);
        }
        const std::string caption = view::LinkedRow::caption(*entry, badges);
        draw->PushClipRect(ImVec2(corner.x, at.y + thumb),
                           ImVec2(corner.x + item_width, corner.y + item_height), true);
        float y = at.y + thumb + 2.0f;
        size_t start = 0;
        while (start <= caption.size()) {
            size_t end = caption.find('\n', start);
            if (end == std::string::npos) end = caption.size();
            const std::string line = caption.substr(start, end - start);
            const float line_width = ImGui::CalcTextSize(line.c_str()).x;
            const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
            const ImVec2 where(corner.x + std::max(0.0f, (item_width - line_width) / 2.0f), y);
            draw->AddText(where, ink, line.c_str());
            if (in_hand) draw->AddText(ImVec2(where.x + 0.6f, where.y), ink, line.c_str());
            y += ImGui::GetTextLineHeight();
            start = end + 1;
        }
        draw->PopClipRect();
        ImGui::PopID();
        ImGui::SameLine();
    }
    ImGui::NewLine();
    ImGui::EndChild();
}

// -- the Grid -------------------------------------------------------------------------------------------------------

void SnippetEditor::grid_pane(float width, float height) {
    request_cells();
    ImGui::BeginChild("##grid", ImVec2(width, height), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const float em = ImGui::GetFontSize();
    // What the page is for: headings, or marks.
    const bool review = grid_.mode() == view::kGridReview;
    if (toggle_button("Orient", !review)) grid_.set_mode(view::kGridOrient);
    ImGui::SetItemTooltip("Draw each snippet's orientation across it.");
    ImGui::SameLine();
    if (toggle_button("Review", review, grid_.review_shown())) {
        grid_.set_mode(view::kGridReview);
    }
    ImGui::SetItemTooltip(
        "Mark a page at a time: click the wrong ones, flag the\ndoubtful ones, "
        "accept the rest.");
    ImGui::SameLine();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(grid_hint(grid_.mode()));
    ImGui::PopTextWrapPos();

    // The picked snippets and the class to give them.
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(grid_.selected_text().c_str());
    ImGui::SameLine(0.0f, em * 0.5f);
    ImGui::TextUnformatted("Class for the picked:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 10.0f);
    grid_.class_text = grid_class_text_;
    char buffer[256];
    std::snprintf(buffer, sizeof buffer, "%s", grid_class_text_.c_str());
    if (ImGui::InputText("##pick_class", buffer, sizeof buffer,
                         ImGuiInputTextFlags_EnterReturnsTrue)) {
        grid_class_text_ = buffer;
        grid_.class_text = grid_class_text_;
        grid_.apply_class();
    } else {
        grid_class_text_ = buffer;
        grid_.class_text = grid_class_text_;
    }
    text_active_ = text_active_ || ImGui::IsItemActive();
    ImGui::SetItemTooltip(
        "The class to give every picked snippet. Pick one, or type a new name "
        "- it becomes a class. Enter applies it.");
    ImGui::SameLine(0.0f, 0.0f);
    if (ImGui::BeginCombo("##pick_classes", "", ImGuiComboFlags_NoPreview)) {
        for (const std::string& name : grid_.classes()) {
            if (ImGui::Selectable(name.c_str(), name == grid_class_text_)) {
                grid_class_text_ = name;
                grid_.class_text = name;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!grid_.can_change_class());
    if (ImGui::Button("Change class")) grid_.apply_class();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(
        "Give every picked snippet the class beside - those labels only, not "
        "the labels linked to them; with One per object on, every view of "
        "each picked object. One undo step.\nClick picks a snippet, "
        "Ctrl+click adds one, Shift+click a run, Ctrl+A the page, Escape "
        "none.");

    // The page.
    const float pager_height = ImGui::GetFrameHeightWithSpacing();
    ImGui::BeginChild("##cells",
                      ImVec2(0.0f, std::max(em * 6.0f,
                                            ImGui::GetContentRegionAvail().y -
                                                pager_height)),
                      ImGuiChildFlags_Borders);
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const float side = std::round(view::SnippetGrid::kCellPx * unit);
    const float spacing = 12.0f * unit;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(spacing, spacing));
    const auto& cells = grid_.cells();
    for (size_t i = 0; i < cells.size(); ++i) {
        if (i % view::SnippetGrid::kColumns != 0) ImGui::SameLine();
        grid_cell(cells[i], side);
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();

    // The pager.
    if (review) {
        if (ImGui::Button("Accept the rest of the page (A)")) grid_.accept_page();
        ImGui::SetItemTooltip(
            "Accept every snippet on this page that is not marked, and go\non to "
            "the next page. Rejected and flagged ones stay as they are.");
        ImGui::SameLine();
    }
    const float tail = ImGui::CalcTextSize("< Previous").x +
                       ImGui::CalcTextSize("Next >").x +
                       ImGui::CalcTextSize(grid_.page_text().c_str()).x +
                       ImGui::GetStyle().FramePadding.x * 4.0f +
                       ImGui::GetStyle().ItemSpacing.x * 2.0f;
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - tail;
    if (right > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(right);
    ImGui::BeginDisabled(!grid_.can_go_back());
    if (ImGui::Button("< Previous")) grid_.step_page(-1);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(grid_.page_text().c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(!grid_.can_go_on());
    if (ImGui::Button("Next >")) grid_.step_page(1);
    ImGui::EndDisabled();
    ImGui::EndChild();
}

void SnippetEditor::grid_cell(LabelId id, float side) {
    ImGui::PushID(static_cast<int>(id));
    ImGui::BeginGroup();
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##cell", ImVec2(side, side),
                           ImGuiButtonFlags_MouseButtonLeft |
                               ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 far(corner.x + side, corner.y + side);
    // Screen pixels per snippet pixel: the cell is its snippet 1:1, larger
    // on a screen scaled up.
    const float unit = side / view::SnippetGrid::kCellPx;
    draw->AddRectFilled(corner, far, kCanvasGround);
    const auto found = cell_pictures_.find(id);
    if (found != cell_pictures_.end() && found->second) {
        const raster::RgbImage& picture = *found->second;
        draw->AddImage(ImTextureRef(static_cast<ImTextureID>(texture_of(found->second))),
                       corner,
                       ImVec2(corner.x + picture.width * unit,
                              corner.y + picture.height * unit));
    }
    const view::SnippetEntry* entry = strip_.entry(id);
    const bool review = grid_.mode() == view::kGridReview;
    const ImGuiIO& io = ImGui::GetIO();
    // A heading being drawn on this cell: its arrow, from the press to the
    // pointer, in place of the one stored.
    if (press_ && press_->id == id && press_->drags &&
        ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        draw->PushClipRect(corner, far, true);
        draw_arrow(draw,
                   ImVec2(corner.x + press_->local.x * unit, corner.y + press_->local.y * unit),
                   io.MousePos, kLinePreview);
        draw->PopClipRect();
    } else if (entry != nullptr && grid_.orientation_shown() &&
               entry->orientation_px_rad) {
        // The heading: a centred arrow.
        const ImU32 colour = entry->orientation_derived ? kDerivedColour : kManualColour;
        const float half = side * 0.35f;
        const ImVec2 centre(corner.x + side / 2.0f, corner.y + side / 2.0f);
        const float rad = static_cast<float>(*entry->orientation_px_rad);
        const float dx = std::cos(rad) * half;
        const float dy = -std::sin(rad) * half;
        draw_arrow(draw, ImVec2(centre.x - dx, centre.y - dy),
                   ImVec2(centre.x + dx, centre.y + dy), colour);
    }
    // A border in the heading's colour while not in Review mode.
    if (entry != nullptr && grid_.orientation_shown() && entry->orientation_px_rad) {
        const ImU32 colour = entry->orientation_derived ? kDerivedColour : kManualColour;
        if (!review) {
            draw->AddRect(ImVec2(corner.x + 1, corner.y + 1),
                          ImVec2(far.x - 2, far.y - 2), colour, 0.0f, 0, 3.0f);
        }
    }
    if (review) {
        // What the review found: a border in its colour and its mark in the
        // corner; a rejected one dimmed and struck through as well.
        const std::string status = grid_.cell_review(id);
        ImU32 colour = 0;
        if (status == kReviewAccepted) colour = kAccepted;
        if (status == kReviewRejected) colour = kRejected;
        if (status == kReviewRecheck) colour = kRecheck;
        if (colour != 0) {
            if (status == kReviewRejected) {
                draw->AddRectFilled(corner, far, IM_COL32(0, 0, 0, 120));
                draw->AddLine(ImVec2(corner.x + 16, corner.y + 16),
                              ImVec2(far.x - 16, far.y - 16), colour, 3.0f);
                draw->AddLine(ImVec2(far.x - 16, corner.y + 16),
                              ImVec2(corner.x + 16, far.y - 16), colour, 3.0f);
            }
            draw->AddRect(ImVec2(corner.x + 2, corner.y + 2),
                          ImVec2(far.x - 2, far.y - 2), colour, 0.0f, 0, 4.0f);
            if (status != kReviewRejected) {
                const ImVec2 tab(far.x - 30, corner.y + 4);
                draw->AddRectFilled(tab, ImVec2(tab.x + 26, tab.y + 26), colour);
                const ImU32 ink = IM_COL32(25, 25, 25, 255);
                if (status == kReviewAccepted) {
                    const ImVec2 tick[3] = {ImVec2(tab.x + 6, tab.y + 14),
                                            ImVec2(tab.x + 11, tab.y + 19),
                                            ImVec2(tab.x + 20, tab.y + 7)};
                    draw->AddPolyline(tick, 3, ink, 0, 3.0f);
                } else {
                    const ImVec2 size = ImGui::CalcTextSize("?");
                    draw->AddText(ImVec2(tab.x + (26 - size.x) / 2.0f,
                                         tab.y + (26 - size.y) / 2.0f),
                                  ink, "?");
                }
            }
        }
    }
    if (grid_.is_selected(id)) {
        draw->AddRectFilled(corner, far, kSelectTint);
        draw->AddRect(ImVec2(corner.x + 6, corner.y + 6), ImVec2(far.x - 6, far.y - 6),
                      kSelectColour, 0.0f, 0, 3.0f);
    }

    // The clicks, as the Python cell takes them: judged at the release, a
    // click picks (or, in Review mode, rejects) and a drag draws; Ctrl or
    // Shift can only pick; a double-click opens the snippet.
    // In Orient mode, with the Orientation section on, a plain left drag
    // draws the heading and a right-click clears it.
    const bool orients = !review && grid_.orientation_shown();
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            press_.reset();
            grid_.open_requested(id);
        } else {
            const bool mods = io.KeyCtrl || io.KeyShift;
            Press press;
            press.id = id;
            press.at = io.MousePos;
            press.local = ImVec2(std::floor(io.MousePos.x - corner.x) / unit,
                                 std::floor(io.MousePos.y - corner.y) / unit);
            press.ctrl = io.KeyCtrl;
            press.shift = io.KeyShift;
            press.armed = review && !mods;
            press.drags = orients && !mods;
            press_ = press;
        }
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        if (review) {
            grid_.review_clicked(id, kReviewRecheck, ImGui::GetTime());
        } else if (orients) {
            sections_.orientation.clear(id);
        }
    }
    if (press_ && press_->id == id && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        const Press press = *press_;
        press_.reset();
        const float dx = io.MousePos.x - press.at.x;
        const float dy = io.MousePos.y - press.at.y;
        const bool inside = hovered;
        const bool clicked = inside && std::hypot(dx, dy) < kMinDragPx;
        if (press.ctrl || press.shift) {
            if (clicked) grid_.pick(id, press.ctrl, press.shift);
        } else if (!review && clicked) {
            grid_.pick(id, false, false);
        } else if (review && press.armed && inside) {
            grid_.review_clicked(id, kReviewRejected, ImGui::GetTime());
        } else if (press.drags && std::hypot(dx, dy) >= kMinDragPx) {
            // Let go anywhere - off the cell too: the heading is the line.
            sections_.orientation.grid_line(
                id, press.local.x, press.local.y,
                std::floor(io.MousePos.x - corner.x) / unit,
                std::floor(io.MousePos.y - corner.y) / unit);
        }
    }
    const std::string caption = grid_.caption(id);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + side);
    const float width = ImGui::CalcTextSize(caption.c_str(), nullptr, false, side).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (side - width) / 2.0f));
    ImGui::TextUnformatted(caption.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    ImGui::PopID();
}

// -- the column -----------------------------------------------------------------------------------------------------

void SnippetEditor::section_column(float width, float height) {
    ImGui::BeginChild("##column", ImVec2(width, height), ImGuiChildFlags_Borders);
    class_box();
    for (const SectionName& section : kSections) {
        ImGui::Spacing();
        ImGui::PushID(section.key);
        bool on = sections_shown_[section.key];
        if (ImGui::Checkbox(section.title, &on)) {
            sections_shown_[section.key] = on;
            apply_sections();
        }
        ImGui::SetItemTooltip("Switch the %s section on or off.", section.title);
        const char* note = view_note(section.key, single_);
        if (on && note[0] != '\0') {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", note);
            ImGui::PopTextWrapPos();
        }
        if (on) {
            ImGui::Indent();
            section_panel(section.key);
            ImGui::Unindent();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    remove_dialog();
    mask_message();
}

namespace {

void wrapped(const char* text) {
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
}

void hint(const char* text) {
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", text);
    ImGui::PopTextWrapPos();
}

// A text field left this frame (a click elsewhere, Enter, Escape): true,
// and whether by Escape.
bool left_field(bool* escaped) {
    if (!ImGui::IsItemDeactivated()) return false;
    *escaped = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    return true;
}

}  // namespace

void SnippetEditor::section_panel(const std::string& key) {
    if (key == "notes") {
        notes_panel();
    } else if (key == "orientation") {
        orientation_panel();
    } else if (key == "size") {
        size_panel();
    } else if (key == "confidence") {
        confidence_panel();
    } else if (key == "review") {
        review_panel();
    } else if (key == "masks") {
        masks_panel();
    }
}

void SnippetEditor::notes_panel() {
    view::NotesSection& notes = sections_.notes;
    // Written about the snippet in hand, which the Grid does not show.
    ImGui::BeginDisabled(!single_);
    // The fields are the snippet's own: another snippet, other fields, so
    // one still being typed in is not carried over to it.
    ImGui::PushID(static_cast<int>(sections_.orientation.in_hand().value_or(0)));
    ImGui::BeginDisabled(!notes.enabled());
    ImGui::TextUnformatted("Description:");
    const ImGuiStyle& style = ImGui::GetStyle();
    const float three_lines = ImGui::GetTextLineHeight() * 3.0f + style.FramePadding.y * 2.0f;
    ImGui::InputTextMultiline("##description", &notes.description,
                              ImVec2(-FLT_MIN, three_lines),
                              ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::IsItemEdited()) notes.description_typed = true;
    text_active_ = text_active_ || ImGui::IsItemActive() || ImGui::IsItemDeactivated();
    if (notes.description.empty() && !ImGui::IsItemActive()) {
        const ImVec2 at = ImGui::GetItemRectMin();
        ImGui::GetWindowDrawList()->AddText(
            ImVec2(at.x + style.FramePadding.x, at.y + style.FramePadding.y),
            ImGui::GetColorU32(ImGuiCol_TextDisabled), "Nothing written yet.");
    }
    bool escaped = false;
    if (left_field(&escaped)) {
        // Escape puts back what is stored; leaving stores what is there.
        if (escaped) notes.put_back();
        notes.store_description();
    }
    ImGui::SetItemTooltip(
        "A note on this label alone. Stored when you click elsewhere or press "
        "Ctrl+Enter; Escape puts back what was stored.");
    ImGui::TextUnformatted("Group ID:");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##group", "No shared name", &notes.group_id,
                             ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::IsItemEdited()) notes.group_typed = true;
    text_active_ = text_active_ || ImGui::IsItemActive() || ImGui::IsItemDeactivated();
    if (left_field(&escaped)) {
        if (escaped) notes.put_back();
        notes.store_group_id();
    }
    ImGui::SetItemTooltip(
        "One name for the whole object: every label linked to this one takes "
        "it.\nStored when you click elsewhere or press Enter; Escape puts back "
        "what was stored.");
    ImGui::EndDisabled();
    ImGui::PopID();
    hint("Stored when you click away, or with Ctrl+Enter (Enter for the Group "
         "ID). The Group ID is shared by linked labels; the description is not.");
    ImGui::EndDisabled();
}

void SnippetEditor::orientation_panel() {
    view::OrientationSection& orientation = sections_.orientation;
    wrapped(orientation.readout().c_str());
    ImGui::BeginDisabled(!orientation.can_clear());
    if (ImGui::Button("Clear##orientation")) orientation.clear_in_hand();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(
        "Remove this snippet's orientation (right-click on it in the\ngrid does "
        "the same).");
    ImGui::Checkbox("Apply heading to linked labels", &orientation.propagate);
    ImGui::SetItemTooltip(
        "When a label has linked labels (same object on other images),\ngive them "
        "the drawn TRUE-NORTH heading too - each one's pixel\nangle is derived "
        "through its own image's georeferencing.\nPropagated orientations show "
        "violet until drawn over.");
    hint("Draw from the object's tail to its nose - on a snippet in the Grid view, "
         "or with the Orient tool in the Single view. Right-click clears it.");
}

void SnippetEditor::size_panel() {
    view::SizeSection& size = sections_.size;
    using Target = view::SizeSection::Target;
    // Measured on the snippet in hand, which the Grid does not show.
    ImGui::BeginDisabled(!single_);
    wrapped("With the Measure tool, draw the length, then the width. The next "
            "line sets:");
    ImGui::BeginDisabled(!size.available());
    const std::string length = size.length_text() + "##length";
    if (ImGui::RadioButton(length.c_str(), size.target() == Target::Length)) {
        size.set_target(Target::Length);
    }
    ImGui::SetItemTooltip("The next line drawn sets the length (key L).");
    const std::string width = size.width_text() + "##width";
    if (ImGui::RadioButton(width.c_str(), size.target() == Target::Width)) {
        size.set_target(Target::Width);
    }
    ImGui::SetItemTooltip("The next line drawn sets the width (key W).");
    ImGui::EndDisabled();
    if (!size.live_text().empty()) ImGui::TextUnformatted(size.live_text().c_str());
    const std::string note = size.note();
    if (!note.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kNoteInk);
        wrapped(note.c_str());
        ImGui::PopStyleColor();
    }
    if (ImGui::Checkbox("Apply size to linked labels", &size.share_with_linked) &&
        !for_picture_) {
        settings_.set_flag(kSizeLinkedKey, size.share_with_linked);
    }
    ImGui::SetItemTooltip(
        "On: every label of the same object gets this size - measure\nits best "
        "view once. Off: each view is measured on its own.");
    ImGui::BeginDisabled(!size.can_clear());
    if (ImGui::Button("Clear##size")) size.clear();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(
        "Take the length and width off this label (or right-click the snippet "
        "with the Measure tool).");
    hint("Metres on the ground, measured on the ellipsoid. Right-click clears; L "
         "and W choose the line.");
    ImGui::EndDisabled();
}

void SnippetEditor::confidence_panel() {
    view::ConfidenceSection& confidence = sections_.confidence;
    // Rated on the snippet in hand, which the Grid does not show - all but
    // Suggest ratings..., which is not about it.
    ImGui::BeginDisabled(!single_);
    wrapped("How sure are you of this label?  1 lowest, 5 highest.");
    ImGui::BeginDisabled(!confidence.enabled());
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float button = std::max(ImGui::GetFrameHeight(),
                                  (ImGui::GetContentRegionAvail().x - spacing * 4.0f) / 5.0f);
    for (int value = 1; value <= 5; ++value) {
        if (value > 1) ImGui::SameLine();
        const bool on = confidence.value() == value;
        if (on) {
            ImGui::PushStyleColor(ImGuiCol_Button,
                                  ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        const std::string label = std::to_string(value);
        if (ImGui::Button(label.c_str(), ImVec2(button, 0.0f))) confidence.rate(value);
        if (on) ImGui::PopStyleColor();
        ImGui::SetItemTooltip("Rate this label %d of 5 (key %d).", value, value);
    }
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!confidence.can_clear());
    if (ImGui::Button("Clear##confidence")) confidence.rate(0);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Leave this label unrated (key 0).");
    ImGui::Checkbox("Advance after rating", &confidence.advance);
    ImGui::SetItemTooltip(
        "After a key 1-5, move to the next snippet - a rating pass without the "
        "mouse.\nClearing with 0, and the buttons, stay on the snippet.");
    hint("Keys 1-5 rate the snippet in hand; 0 clears. Unrated labels export as 0.");
    ImGui::EndDisabled();
    // Greyed, saying why, once the model has been looked for and not found.
    const std::optional<std::string> why = suggest_why ? suggest_why() : std::nullopt;
    ImGui::BeginDisabled(!on_suggest || why.has_value());
    if (ImGui::Button("Suggest ratings...") && on_suggest) on_suggest();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(
        "%s", why ? why->c_str()
                  : "Train on the ratings given so far and suggest a rating for "
                    "every label without one - to look over, correct and accept.");
}

void SnippetEditor::review_panel() {
    view::ReviewSection& review = sections_.review;
    // In the Grid view, Review mode marks a page at a time instead.
    ImGui::BeginDisabled(!single_);
    ImGui::TextUnformatted(review.status_text().c_str());
    ImGui::BeginDisabled(!review.enabled());
    struct Mark {
        const char* status;
        const char* text;
        const char* tip;
    };
    const Mark marks[] = {
        {kReviewAccepted, "Accept", "The label is right. (key A)"},
        {kReviewRejected, "Reject",
         "The label is wrong: kept in the project, left out of the HDF5 and "
         "sub-image exports, drawn dimmed. (key X)"},
        {kReviewRecheck, "Look again", "Not sure: stays on the Needs review list. (key F)"},
    };
    bool first = true;
    for (const Mark& mark : marks) {
        if (!first) flow(button_width(mark.text));
        first = false;
        if (toggle_button(mark.text, review.status() == mark.status)) review.mark(mark.status);
        ImGui::SetItemTooltip("%s", mark.tip);
    }
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!review.can_clear());
    if (ImGui::Button("Clear##review")) review.mark("");
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Back to not reviewed.");
    ImGui::Checkbox("Advance after marking", &review.advance);
    ImGui::SetItemTooltip(
        "After A, X or F, move to the next snippet - a review pass without the "
        "mouse.");
    ImGui::BeginDisabled(!review.enabled());
    if (ImGui::Button("Remove label")) remove_in_hand();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(
        "Take the label out of the project - masks and links too; one undo step, "
        "Ctrl+Z puts it back. The editor moves to the next snippet. (key Delete)");
    hint("Keys: A accept, X reject, F look again; Delete removes the label.");
    ImGui::EndDisabled();
}

void SnippetEditor::masks_panel() {
    // Masks are painted in the Single view: the Grid shows no masks.
    ImGui::BeginDisabled(!single_);
    const float em = ImGui::GetFontSize();
    const bool editable = masks_.editable();
    ImGui::TextUnformatted("Masks on this snippet:");
    const std::vector<view::MaskRow> rows = masks_.rows();
    ImGui::BeginChild("##mask_list",
                      ImVec2(-FLT_MIN, ImGui::GetTextLineHeightWithSpacing() * 5.0f +
                                           ImGui::GetStyle().WindowPadding.y * 2.0f),
                      ImGuiChildFlags_Borders);
    for (size_t i = 0; i < rows.size(); ++i) {
        const view::MaskRow& row = rows[i];
        ImGui::PushID(static_cast<int>(i));
        // A swatch of the mask's colour, then its name.
        const ImVec2 corner = ImGui::GetCursorScreenPos();
        const float swatch = std::round(em * 0.75f);
        const float line = ImGui::GetTextLineHeight();
        if (row.unreadable) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(150 / 255.0f, 150 / 255.0f,
                                                        150 / 255.0f, 1.0f));
        }
        const std::string text = "      " + row.name;
        if (ImGui::Selectable(text.c_str(), row.current) && !row.current) {
            masks_.pick_mask(static_cast<int>(i));
        }
        if (row.unreadable) {
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip(
                "This mask's encoding could not be read. It is kept exactly as "
                "stored and cannot be edited.");
        }
        ImGui::GetWindowDrawList()->AddRectFilled(
            ImVec2(corner.x + 2.0f, corner.y + (line - swatch) / 2.0f),
            ImVec2(corner.x + 2.0f + swatch, corner.y + (line + swatch) / 2.0f),
            IM_COL32(row.colour[0], row.colour[1], row.colour[2], 255));
        ImGui::PopID();
    }
    ImGui::EndChild();

    // The name the next Add Mask gives: typed, or picked from the
    // project's names.
    ImGui::TextUnformatted("Mask name to add:");
    const float arrow = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(std::max(em * 4.0f, ImGui::GetContentRegionAvail().x - arrow));
    std::string name = masks_.mask_name_text();
    if (ImGui::InputText("##mask_name", &name)) masks_.set_mask_name_text(name);
    text_active_ = text_active_ || ImGui::IsItemActive() || ImGui::IsItemDeactivated();
    const char* name_tip =
        "The name Add Mask gives the next mask. Type a new one, or\npick a name "
        "already used in this project; choosing a name\nthis snippet already has "
        "selects that mask to paint.";
    ImGui::SetItemTooltip("%s", name_tip);
    ImGui::SameLine(0.0f, 0.0f);
    if (ImGui::ArrowButton("##mask_names", ImGuiDir_Down)) ImGui::OpenPopup("##names");
    ImGui::SetItemTooltip("%s", name_tip);
    if (ImGui::BeginPopup("##names")) {
        for (const std::string& each : masks_.mask_names()) {
            if (ImGui::Selectable(each.c_str(), each == masks_.mask_name_text())) {
                masks_.choose_mask_name(each);
            }
        }
        ImGui::EndPopup();
    }
    if (!masks_.name_note().empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kNoteInk);
        ImGui::TextWrapped("%s", masks_.name_note().c_str());
        ImGui::PopStyleColor();
    }

    const char* read_only = view::SnippetMasks::read_only_tip();
    ImGui::BeginDisabled(!editable);
    if (ImGui::Button("Add Mask")) masks_.add_mask();
    ImGui::SetItemTooltip("%s", editable ? "Add a mask with the name above and start "
                                           "painting it."
                                         : read_only);
    flow(button_width("Delete"));
    if (ImGui::Button("Delete##mask")) masks_.delete_mask();
    if (!editable) ImGui::SetItemTooltip("%s", read_only);
    if (ImGui::Button("Fill Enclosed")) masks_.fill_enclosed();
    ImGui::SetItemTooltip(
        "Draw a closed outline with a thin brush, then fill its\ninside in one "
        "click. Refused when the outline has a gap\n(nothing is actually "
        "enclosed).");
    ImGui::EndDisabled();
    flow(button_width("Allow Overlap"));
    if (toggle_button("Allow Overlap", masks_.allow_overlap())) {
        masks_.set_allow_overlap(!masks_.allow_overlap());
    }
    ImGui::SetItemTooltip(
        "On: masks may be painted over each other.\nOff: a stroke stops at other "
        "masks' pixels, and Fill\nEnclosed treats them as edges - draw the shadow "
        "up to the\nhull and the hull closes it.");
    ImGui::BeginDisabled(!editable);
    if (ImGui::Button("Grow")) masks_.grow();
    ImGui::SetItemTooltip(
        "Make the active mask one pixel wider all round. It stops at\nother masks "
        "unless Allow Overlap is on.");
    flow(button_width("Shrink"));
    if (ImGui::Button("Shrink")) masks_.shrink();
    ImGui::SetItemTooltip("Make the active mask one pixel narrower all round.");
    if (ImGui::Button("Remove Specks")) masks_.remove_specks();
    ImGui::SetItemTooltip(
        "Remove the separate pieces of the active mask that are\nsmaller than the "
        "brush - specks a wand click or a stroke left\nbehind. The brush size says "
        "how small; the largest piece\nalways stays.");
    ImGui::EndDisabled();
    if (!masks_.tidy_note().empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", masks_.tidy_note().c_str());
        ImGui::PopStyleColor();
    }
    ImGui::TextUnformatted("Object vs background (raw values):");
    ImGui::TextWrapped("%s", masks_.stats_text().c_str());
    ImGui::EndDisabled();
}

void SnippetEditor::mask_message() {
    // Fill Enclosed found nothing enclosed: said in a box, as the Python
    // app's QMessageBox.information.
    if (mask_box_open_ && mask_box_) {
        ImGui::OpenPopup(mask_box_->first.c_str());
        mask_box_open_ = false;
    }
    if (!mask_box_) return;
    ImGui::SetNextWindowPos(ImGui::GetWindowViewport()->GetCenter(), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(mask_box_->first.c_str(), nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize |
                                    ImGuiWindowFlags_NoSavedSettings)) {
        if (!ImGui::IsPopupOpen(mask_box_->first.c_str())) mask_box_.reset();
        return;
    }
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
    ImGui::TextUnformatted(mask_box_->second.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    if (ImGui::Button("OK", ImVec2(ImGui::GetFontSize() * 5.0f, 0.0f)) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
        ImGui::IsKeyPressed(ImGuiKey_Enter, false)) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        mask_box_.reset();
        return;
    }
    ImGui::EndPopup();
}

void SnippetEditor::remove_dialog() {
    // A label with something a glance might miss - painted masks, a linked
    // object - is asked about first; No is the default.
    if (remove_open_) {
        ImGui::OpenPopup(kRemoveTitle);
        remove_open_ = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetWindowViewport()->GetCenter(), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kRemoveTitle, nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize |
                                    ImGuiWindowFlags_NoSavedSettings)) {
        return;
    }
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
    ImGui::TextUnformatted(remove_question_.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    bool answered = false;
    bool yes = false;
    if (ImGui::Button("Yes", ImVec2(ImGui::GetFontSize() * 5.0f, 0.0f))) {
        answered = yes = true;
    }
    ImGui::SameLine();
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    if (ImGui::Button("No", ImVec2(ImGui::GetFontSize() * 5.0f, 0.0f)) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        answered = true;
    }
    if (answered) {
        // Still the label asked about: the answer is for it alone.
        if (yes && remove_asked_ && sections_.orientation.in_hand() == remove_asked_) {
            sections_.review.remove();
        }
        remove_asked_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void SnippetEditor::class_box() {
    const view::SnippetEntry* entry = strip_.current_entry();
    const bool enabled = entry != nullptr && single_;
    ImGui::SeparatorText("Label class");
    ImGui::BeginDisabled(!enabled);
    const float arrow = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - arrow);
    char buffer[256];
    std::snprintf(buffer, sizeof buffer, "%s", class_text_.c_str());
    const bool entered = ImGui::InputText("##label_class", buffer, sizeof buffer,
                                          ImGuiInputTextFlags_EnterReturnsTrue);
    class_typing_ = ImGui::IsItemActive();
    text_active_ = text_active_ || class_typing_;
    class_text_ = buffer;
    if (entered) {
        // A choice made (Enter leaves the box): the keys go back to the
        // window.
        class_typing_ = false;
        change_class(class_text_);
        show_class();
    } else if (ImGui::IsItemDeactivated() && !class_typing_) {
        // Left without Enter: not a choice; the class as it is.
        show_class();
    }
    ImGui::SetItemTooltip(
        "The class of the snippet in hand. Pick one, or type a new name and "
        "press Enter to create it (Ctrl+1-9 in the Single view).");
    ImGui::SameLine(0.0f, 0.0f);
    if (ImGui::BeginCombo("##label_classes", "", ImGuiComboFlags_NoPreview |
                                                     ImGuiComboFlags_PopupAlignLeft)) {
        std::vector<std::string> names = classes_;
        if (entry != nullptr && !entry->class_name.empty() &&
            std::find(names.begin(), names.end(), entry->class_name) == names.end()) {
            names.push_back(entry->class_name);    // a class since removed
        }
        for (const std::string& name : names) {
            if (ImGui::Selectable(name.c_str(),
                                  entry != nullptr && name == entry->class_name)) {
                change_class(name);
                show_class();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::Checkbox("Also change linked labels", &class_linked_);
    ImGui::SetItemTooltip(
        "Give every label linked to this one the same class - they are the same "
        "object. Untick to change only this snippet.");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled(
        "Ctrl+1-9 picks a class by its place in the list; a new name typed "
        "here becomes a class.");
    ImGui::PopTextWrapPos();
}

void SnippetEditor::footer() {
    ImGui::Separator();
    const float button = ImGui::CalcTextSize("Save Project").x +
                         ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x - button -
                           ImGui::GetStyle().ItemSpacing.x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(saved_ ? kSavedInk : kUnsavedInk, "%s", save_text_.c_str());
    ImGui::PopTextWrapPos();
    ImGui::SameLine();
    const float right =
        ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - button;
    if (right > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(right);
    ImGui::BeginDisabled(saved_);
    if (ImGui::Button("Save Project")) request_save();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(
        "Write the project - everything recorded here included - to its file "
        "(Ctrl+S).");
}

// -- keys -------------------------------------------------------------------------------------------------------------

namespace {

struct KeyName {
    ImGuiKey key;
    view::SnippetKey snippet;
    char character;
};

constexpr KeyName kKeys[] = {
    {ImGuiKey_Space, view::SnippetKey::Space, 0},
    {ImGuiKey_Escape, view::SnippetKey::Escape, 0},
    {ImGuiKey_Enter, view::SnippetKey::Enter, 0},
    {ImGuiKey_KeypadEnter, view::SnippetKey::Enter, 0},
    {ImGuiKey_Backspace, view::SnippetKey::Backspace, 0},
    {ImGuiKey_Delete, view::SnippetKey::Delete, 0},
    {ImGuiKey_Tab, view::SnippetKey::Tab, 0},
    {ImGuiKey_LeftArrow, view::SnippetKey::Left, 0},
    {ImGuiKey_RightArrow, view::SnippetKey::Right, 0},
    {ImGuiKey_UpArrow, view::SnippetKey::Up, 0},
    {ImGuiKey_DownArrow, view::SnippetKey::Down, 0},
    {ImGuiKey_Home, view::SnippetKey::Home, 0},
    {ImGuiKey_End, view::SnippetKey::End, 0},
    {ImGuiKey_PageUp, view::SnippetKey::PageUp, 0},
    {ImGuiKey_PageDown, view::SnippetKey::PageDown, 0},
    {ImGuiKey_Minus, view::SnippetKey::Minus, 0},
    {ImGuiKey_KeypadSubtract, view::SnippetKey::Minus, 0},
    {ImGuiKey_KeypadAdd, view::SnippetKey::Plus, 0},
    {ImGuiKey_Period, view::SnippetKey::Period, 0},
    {ImGuiKey_Comma, view::SnippetKey::Comma, 0},
    {ImGuiKey_LeftBracket, view::SnippetKey::LeftBracket, 0},
    {ImGuiKey_RightBracket, view::SnippetKey::RightBracket, 0},
};

}  // namespace

void SnippetEditor::keys() {
    if (!focused_) return;
    const ImGuiIO& io = ImGui::GetIO();
    view::KeyContext context;
    context.focus = text_active_     ? view::KeyFocus::Text
                    : number_active_ ? view::KeyFocus::Number
                                     : view::KeyFocus::Window;
    context.single_view = single_;
    context.polygon_open = masks_.has_polygon();
    for (const Tool& tool : tools()) {
        if (tool_enabled(tool)) context.tool_letters += tool.letter;
    }
    const auto take = [&](view::SnippetKey key, char character, ImGuiKey imgui) {
        if (!ImGui::IsKeyPressed(imgui, true)) return;
        view::KeyPress press;
        press.key = key;
        press.character = character;
        press.ctrl = io.KeyCtrl;
        press.shift = io.KeyShift;
        press.alt = io.KeyAlt;
        press.repeat = !ImGui::IsKeyPressed(imgui, false);
        press.typed_with_altgr = io.KeyCtrl && io.KeyAlt &&
                                 (key == view::SnippetKey::LeftBracket ||
                                  key == view::SnippetKey::RightBracket);
        const view::KeyAction action = view::route_snippet_key(context, press);
        using Kind = view::KeyAction::Kind;
        switch (action.kind) {
            case Kind::None:
            case Kind::Swallowed:
                break;
            case Kind::Sections:
                // In the sections' order: the Masks section's keys (a shape's
                // Enter, Backspace and Escape, [ and ], H) before Size's,
                // Confidence's and Review's.
                if (section_on("masks") && masks_.key_pressed(key, character)) break;
                section_key(key == view::SnippetKey::Character ? character : '\0',
                            key == view::SnippetKey::Delete);
                break;
            case Kind::Undo:
                grid_.flush_review();
                if (on_undo) on_undo();
                break;
            case Kind::Redo:
                grid_.flush_review();
                if (on_redo) on_redo();
                break;
            case Kind::GridSelectAll:
                grid_.select_all();
                break;
            case Kind::GridKey:
                grid_.key_pressed(key == view::SnippetKey::Character ? character : 0,
                                  key == view::SnippetKey::Escape);
                break;
            case Kind::ClassAt:
                class_at(action.index);
                break;
            case Kind::Step:
                strip_.cycle(action.delta);
                break;
            case Kind::ShowOnMap:
                show_on_map();
                break;
            case Kind::Tool:
                for (const Tool& tool : tools()) {
                    if (tool.letter == action.letter && tool_enabled(tool)) {
                        set_tool(tool.id);
                    }
                }
                break;
            case Kind::Context:
                set_context(!context_on());
                break;
        }
    };
    for (const KeyName& name : kKeys) take(name.snippet, name.character, name.key);
    for (int i = 0; i < 26; ++i) {
        take(view::SnippetKey::Character, static_cast<char>('A' + i),
             static_cast<ImGuiKey>(ImGuiKey_A + i));
    }
    for (int i = 0; i < 10; ++i) {
        take(view::SnippetKey::Character, static_cast<char>('0' + i),
             static_cast<ImGuiKey>(ImGuiKey_0 + i));
    }
    // Every key let go, for the masks: H held ends the look under them.
    for (const KeyName& name : kKeys) {
        if (ImGui::IsKeyReleased(name.key)) masks_.key_released(name.snippet, name.character);
    }
    for (int i = 0; i < 26; ++i) {
        if (ImGui::IsKeyReleased(static_cast<ImGuiKey>(ImGuiKey_A + i))) {
            masks_.key_released(view::SnippetKey::Character, static_cast<char>('A' + i));
        }
    }
    // Ctrl+S: the one save in this window.
    if (io.KeyCtrl && !io.KeyShift && !io.KeyAlt &&
        ImGui::IsKeyPressed(ImGuiKey_S, false) && !text_active_) {
        request_save();
    }
}

// -- a script's steps ------------------------------------------------------------------------------------------------

bool SnippetEditor::run_command(const std::string& command) {
    const size_t colon = command.find(':');
    const std::string what = command.substr(0, colon);
    const std::string rest =
        colon == std::string::npos ? std::string() : command.substr(colon + 1);
    const auto number = [&rest]() { return std::strtod(rest.c_str(), nullptr); };
    const auto on = [&rest]() { return rest == "on" || rest == "1" || rest == "true"; };
    if (what == "open") {
        open();
        return true;
    }
    if (what == "close") {
        close();
        return true;
    }
    if (!open_) open();
    if (what == "view") {
        set_view(rest != "grid");
    } else if (what == "select") {
        follow();
        strip_.select(static_cast<LabelId>(number()));
    } else if (what == "step") {
        strip_.cycle(static_cast<int>(number()));
    } else if (what == "class") {
        strip_.choose_class(static_cast<int>(number()));
    } else if (what == "show") {
        strip_.set_filter_mode(static_cast<int>(number()));
    } else if (what == "one_per_object") {
        strip_.set_one_per_object(on());
    } else if (what == "tool") {
        set_tool(rest);
    } else if (what == "section") {
        const size_t at = rest.find(':');
        sections_shown_[rest.substr(0, at)] =
            at == std::string::npos || rest.substr(at + 1) != "off";
        apply_sections();
    } else if (what == "context") {
        set_context(on());
    } else if (what == "factor") {
        set_context_factor(static_cast<int>(number()));
    } else if (what == "size") {
        set_snippet_size(static_cast<int>(number()));
    } else if (what == "zoom") {
        view_.set_zoom(number(), std::nullopt);
    } else if (what == "fit") {
        view_.reset_zoom();
    } else if (what == "bright") {
        brightness_ = std::max(-100, std::min(100, static_cast<int>(number())));
        apply_adjust();
    } else if (what == "contrast") {
        contrast_ = std::max(-100, std::min(100, static_cast<int>(number())));
        apply_adjust();
    } else if (what == "point") {
        point_shown_ = on();
    } else if (what == "mode") {
        grid_.set_mode(rest);
    } else if (what == "pick") {
        const size_t at = rest.find(':');
        const auto id = static_cast<LabelId>(std::strtoll(rest.c_str(), nullptr, 10));
        const std::string how = at == std::string::npos ? "" : rest.substr(at + 1);
        grid_.pick(id, how == "ctrl", how == "shift");
    } else if (what == "page") {
        grid_.step_page(static_cast<int>(number()));
    } else if (what == "reject" || what == "recheck") {
        grid_.review_clicked(static_cast<LabelId>(number()),
                             what == "reject" ? kReviewRejected
                                              : kReviewRecheck,
                             ImGui::GetTime());
        grid_.flush_review();
    } else if (what == "accept_page") {
        grid_.accept_page();
    } else if (what == "grid_class") {
        grid_class_text_ = rest;
        grid_.class_text = rest;
    } else if (what == "apply_class") {
        grid_.apply_class();
    } else if (what == "label_class") {
        change_class(rest);
    } else if (what == "move") {
        // The Move tool's click, at snippet pixels "x,y".
        const size_t comma = rest.find(',');
        if (comma == std::string::npos) return false;
        move_label_to(std::strtod(rest.c_str(), nullptr),
                      std::strtod(rest.c_str() + comma + 1, nullptr));
    } else if (what == "linked") {
        pick_linked(static_cast<LabelId>(number()));
    } else if (what == "describe" || what == "group_id") {
        // Typed into the Notes field and left.
        view::NotesSection& notes = sections_.notes;
        if (what == "describe") {
            notes.description = rest;
            notes.description_typed = true;
            notes.store_description();
        } else {
            notes.group_id = rest;
            notes.group_typed = true;
            notes.store_group_id();
        }
    } else if (what == "orient" || what == "measure" || what == "grid_orient") {
        // A line, "sx,sy,ex,ey" in snippet pixels (the Grid's: "id:...").
        std::string numbers = rest;
        LabelId id = 0;
        if (what == "grid_orient") {
            const size_t at = rest.find(':');
            if (at == std::string::npos) return false;
            id = static_cast<LabelId>(std::strtoll(rest.c_str(), nullptr, 10));
            numbers = rest.substr(at + 1);
        }
        double v[4] = {0, 0, 0, 0};
        const char* cursor = numbers.c_str();
        for (double& value : v) {
            char* end = nullptr;
            value = std::strtod(cursor, &end);
            if (end == cursor) return false;
            cursor = *end == ',' ? end + 1 : end;
        }
        if (what == "orient") {
            sections_.orientation.single_line(v[0], v[1], v[2], v[3], window_corner());
        } else if (what == "measure") {
            sections_.size.line_moved(v[0], v[1], v[2], v[3]);
            sections_.size.line_drawn(v[0], v[1], v[2], v[3]);
        } else {
            sections_.orientation.grid_line(id, v[0], v[1], v[2], v[3]);
        }
    } else if (what == "rate") {
        sections_.confidence.rate(static_cast<int>(number()));
    } else if (what == "review") {
        sections_.review.mark(rest);
    } else if (what == "key") {
        // A section's key: a letter or digit, or "Delete".
        if (rest.empty()) return false;
        section_key(rest == "Delete" ? '\0' : rest[0], rest == "Delete");
    } else if (what == "remove") {
        remove_in_hand();
    } else if (what == "propagate") {
        sections_.orientation.propagate = on();
    } else if (what == "size_linked") {
        sections_.size.share_with_linked = on();
    } else if (what == "advance_rating") {
        sections_.confidence.advance = on();
    } else if (what == "advance_review") {
        sections_.review.advance = on();
    } else if (what == "mask_name") {
        masks_.set_mask_name_text(rest);
    } else if (what == "mask_choose") {
        masks_.choose_mask_name(rest);
    } else if (what == "mask_add") {
        masks_.add_mask();
    } else if (what == "mask_delete") {
        masks_.delete_mask();
    } else if (what == "mask_pick") {
        masks_.pick_mask(static_cast<int>(number()));
    } else if (what == "mask_tidy") {
        // "grow", "shrink", "specks" or "fill".
        if (rest == "grow") {
            masks_.grow();
        } else if (rest == "shrink") {
            masks_.shrink();
        } else if (rest == "specks") {
            masks_.remove_specks();
        } else if (rest == "fill") {
            masks_.fill_enclosed();
        } else {
            return false;
        }
    } else if (what == "overlap") {
        masks_.set_allow_overlap(on());
    } else if (what == "brush") {
        masks_.set_brush(static_cast<int>(number()));
    } else if (what == "tolerance") {
        masks_.set_tolerance(static_cast<int>(number()));
    } else if (what == "peek") {
        masks_.set_peek(on());
    } else if (what == "mask_key") {
        // A shape's Enter, Backspace or Escape; "[" or "]".
        if (rest == "Enter") return masks_.key_pressed(view::SnippetKey::Enter);
        if (rest == "Backspace") return masks_.key_pressed(view::SnippetKey::Backspace);
        if (rest == "Escape") return masks_.key_pressed(view::SnippetKey::Escape);
        if (rest == "[") return masks_.key_pressed(view::SnippetKey::LeftBracket, '[');
        if (rest == "]") return masks_.key_pressed(view::SnippetKey::RightBracket, ']');
        return false;
    } else if (what == "paint" || what == "erase" || what == "polygon" ||
               what == "wand" || what == "hover") {
        // Points in snippet pixels, "x,y,x,y...": a stroke pressed at the
        // first and let go at the last (paint, erase - the right button);
        // a click at each (polygon); a click (wand); the pointer resting
        // there (hover).
        std::vector<double> v;
        const char* cursor = rest.c_str();
        while (*cursor != '\0') {
            char* end = nullptr;
            const double value = std::strtod(cursor, &end);
            if (end == cursor) return false;
            v.push_back(value);
            cursor = *end == ',' ? end + 1 : end;
        }
        if (v.size() < 2 || v.size() % 2 != 0) return false;
        const double scale = view_.scale();
        const auto at = [&](size_t i, view::MaskButton button) {
            view::MaskPointer pointer;
            pointer.x = v[i];
            pointer.y = v[i + 1];
            pointer.scale = scale;
            pointer.button = button;
            return pointer;
        };
        const view::MaskButton button =
            what == "erase" ? view::MaskButton::Right : view::MaskButton::Left;
        if (what == "hover") {
            masks_.move(at(0, view::MaskButton::None));
        } else if (what == "polygon") {
            for (size_t i = 0; i < v.size(); i += 2) {
                masks_.press(at(i, button));
                masks_.release(at(i, button));
            }
        } else {
            masks_.press(at(0, button));
            for (size_t i = 2; i < v.size(); i += 2) {
                masks_.move(at(i, view::MaskButton::None));
            }
            masks_.release(at(v.size() - 2, button));
        }
    } else if (what == "panes") {
        // "strip,column" widths, for a picture.
        const size_t comma = rest.find(',');
        strip_width_ = static_cast<float>(std::strtod(rest.c_str(), nullptr));
        if (comma != std::string::npos) {
            column_width_ = static_cast<float>(std::strtod(rest.c_str() + comma + 1, nullptr));
        }
    } else {
        return false;
    }
    return true;
}

}  // namespace geolabeller::app
