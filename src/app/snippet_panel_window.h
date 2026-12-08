#pragma once

// View > Snippet Panel (Ctrl+B): every label's snippet in one column beside
// the map, framed as the exports write them - the Python app's
// SnippetPanel (app/snippet_panel.py) in its splitter slot, here a window
// of the main window's dock space, docked to the right of the map the
// first time it is shown.
//
// What it lists, in what order and under what caption is view::SnippetPanel.
// This is the window: the two boxes and the size, the column of tiles, the
// pictures read for the rows in view and a screen either side (the rest as
// they scroll in), and a double-click or Zoom to that shows the label on
// the map. While shown it follows the project: an edit, an undo, another
// project or other Display Settings fill it again, and a tile whose
// picture would look the same keeps the one it has.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <imgui.h>

#include "core/display_settings.h"
#include "raster/snippet_loader.h"
#include "view/session.h"
#include "view/snippet_panel.h"
#include "view/texture_cache.h"

namespace geolabeller::app {

class SnippetPanelWindow {
public:
    static constexpr const char* kTitle = "Snippets";

    // ``wake`` is called on a reader's thread when a picture is ready.
    SnippetPanelWindow(view::Session& session, std::function<void()> wake);
    ~SnippetPanelWindow();
    SnippetPanelWindow(const SnippetPanelWindow&) = delete;
    SnippetPanelWindow& operator=(const SnippetPanelWindow&) = delete;

    bool is_open() const { return open_; }
    // Shown, it is filled from the project; hidden, nothing is read for it.
    void set_open(bool open);

    // Before the dock space is drawn: the first time it is shown, a place
    // for it on the right of the map.
    void place(ImGuiID dockspace);
    // The window, when shown.
    void frame();
    // The app is closing: nothing more is read.
    void closing();
    // Pictures are being read for it.
    bool loading() const;

    // A label to show on the map (Zoom to, or a double-click).
    std::function<void(LabelId)> on_reveal;

    // A picture's steps, "snippets:<what>": "open", "close", "filter:<n or text>",
    // "group:<n>", "size:<px>", "select:<label id>", "reveal:<label id>",
    // "top:<row>".
    bool run_command(const std::string& command);

    const view::SnippetPanel& model() const { return model_; }

private:
    // Everything about a label that changes what its tile shows.
    using ViewKey = std::tuple<std::string, std::string, long long, long long, int,
                               DisplaySettings>;
    struct Tile {
        ViewKey key;
        raster::Picture picture;
        bool failed = false;     // nothing could be read: "(unreadable)"
        bool asked = false;      // its picture asked for since it was made
    };

    void follow();
    void refill();
    // The tiles in line with the model's list: a tile whose key is
    // unchanged keeps its picture; the reads of the ones gone stop.
    void sync_tiles();
    void take_pictures();
    void request_rows(int first, int last, int screen);
    DisplaySettings display_for(const view::SnippetEntry& entry) const;
    ViewKey key_of(const view::SnippetEntry& entry) const;
    void apply_size(int size);

    void controls();
    void column();

    view::Session& session_;
    view::SnippetPanel model_;
    raster::SnippetLoader loader_;
    view::TextureCache textures_;

    bool open_ = false;
    bool place_pending_ = false;
    std::uint64_t seen_epoch_ = ~std::uint64_t{0};
    std::uint64_t seen_serial_ = ~std::uint64_t{0};

    std::vector<LabelId> rows_;
    std::unordered_map<LabelId, Tile> tiles_;
    std::optional<LabelId> selected_;
    std::optional<LabelId> menu_for_;
    bool menu_fresh_ = false;
    int size_edit_ = view::SnippetPanel::kDefaultSize;
    std::optional<int> scroll_to_row_;
};

}  // namespace geolabeller::app
