#include "view/session.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <system_error>

#include "core/canonical_path.h"
#include "core/identity.h"
#include "core/numbers.h"
#include "core/paths.h"
#include "core/project_io.h"
#include "core/sha256.h"
#include "view/pyramid.h"

namespace geolabeller::view {

namespace {

constexpr const char* kUserKey = "user/name";
constexpr const char* kMarkerModeKey = "view/label_markers";

// The record's georeferencing as a header, for a layer made without
// opening the file.
FileHeader header_of(const ImageEntry& image) {
    FileHeader header;
    header.width = image.original_width;
    header.height = image.original_height;
    header.affine = image.affine;
    header.crs = image.crs_key();
    return header;
}

// A file's georeferencing onto its record - when the record has none.
void take_georeferencing(ImageEntry& image, const FileHeader& header) {
    if (image.original_width <= 0) image.original_width = header.width;
    if (image.original_height <= 0) image.original_height = header.height;
    if (image.affine || !header.affine || header.crs.empty()) return;
    image.affine = header.affine;
    image.crs_epsg = header.crs.epsg;
    image.crs_wkt = header.crs.epsg ? std::string() : header.crs.wkt;
}

// The level at which a layer is one picture.
int whole_level_of(const Layer& layer) {
    return whole_level(layer.width, layer.height);
}

bool is_tiff(const std::filesystem::path& path) {
    const std::string extension = extension_lower(to_utf8(path));
    return extension == "tif" || extension == "tiff";
}

bool at_or_under(std::string_view group, std::string_view parent) {
    if (parent.empty()) return true;
    if (group == parent) return true;
    return group.size() > parent.size() &&
           group.substr(0, parent.size()) == parent &&
           group[parent.size()] == '/';
}

}  // namespace

const char* mode_name(Mode mode) {
    switch (mode) {
        case Mode::Pan: return "Pan";
        case Mode::Label: return "Label";
        case Mode::Cycle: return "Cycle";
        case Mode::ViewCycle: return "View Cycle";
        case Mode::LabeledCycle: return "Labeled Cycle";
        case Mode::ObjectCycle: return "Object Cycle";
        case Mode::Waterfall: return "Waterfall";
        case Mode::Ruler: return "Ruler";
    }
    return "";
}

bool is_step_cycle(Mode mode) {
    return mode == Mode::Cycle || mode == Mode::ViewCycle ||
           mode == Mode::LabeledCycle || mode == Mode::ObjectCycle ||
           mode == Mode::Waterfall;
}

bool is_labelling(Mode mode) {
    return mode == Mode::Label || is_step_cycle(mode);
}

std::string Readout::text() const {
    if (!valid) return {};
    char place[96];
    if (pixel) {
        std::snprintf(place, sizeof place, "Pixel: (%.1f, %.1f)", x, y);
    } else {
        std::snprintf(place, sizeof place,
                      "Lon: %.6f\xC2\xB0  Lat: %.6f\xC2\xB0", x, y);
    }
    std::string text = place;
    if (layer_name.empty()) return text;
    const std::string shown =
        layer_group.empty() ? layer_name : layer_group + "/" + layer_name;
    text += (!pixel && nearest) ? "  |  Nearest: " : "  |  Image: ";
    return text + shown;
}

// -- construction ---------------------------------------------------------------

struct Session::Scan {
    std::vector<std::string> files;
    std::vector<std::string> groups;    // the project group of each
    std::atomic<int> done{0};
    std::atomic<bool> cancelled{false};
    int added = 0;
    int failed = 0;
    int plain = 0;
    std::uint64_t epoch = 0;
};

Session::Session(Settings& settings, HeaderReader read_header)
    : settings_(settings), read_header_(std::move(read_header)) {
    const std::string markers = settings_.text(kMarkerModeKey, "every");
    marker_mode_ = markers == "dots"  ? MarkerMode::Dots
                   : markers == "one" ? MarkerMode::One
                                      : MarkerMode::Every;
    camera_.resize(1280, 720);
    camera_.fit({-kWorldEdge, -kWorldEdge / 2, kWorldEdge, kWorldEdge / 2});
    reset_for_project();
}

Session::~Session() {
    if (scan_) scan_->cancelled = true;
}

void Session::deliver(std::function<void()> result) {
    std::lock_guard lock(inbox_lock_);
    inbox_.push_back(std::move(result));
}

bool Session::pump() {
    std::vector<std::function<void()>> arrived;
    {
        std::lock_guard lock(inbox_lock_);
        arrived.swap(inbox_);
    }
    for (const auto& result : arrived) result();
    return !arrived.empty();
}

void Session::tick(double now) {
    now_ = now;
    if (status_until_ > 0.0 && now_ >= status_until_ && !status_.empty()) {
        status_.clear();
        status_until_ = 0.0;
        touch();
    }
    if (cycle_current_removed_) settle_cycle_after_removal();
}

void Session::end_turn() {
    history_.end_turn();
    // The view moved under a pointer at rest (a cycle step, a zoom to a
    // layer, an image switched on): what the status bar says of the place
    // is said again.
    if (pointer_inside_ && (!(camera_.bounds() == readout_view_) ||
                            scene_.version() != readout_scene_)) {
        update_readout(pointer_.x, pointer_.y);
    }
}

void Session::say(std::string text, int ms) {
    status_ = std::move(text);
    status_until_ = ms > 0 ? now_ + ms / 1000.0 : 0.0;
    touch();
}

void Session::clear_status() {
    status_.clear();
    status_until_ = 0.0;
    touch();
}

void Session::notice(std::string text) {
    notice_ = std::move(text);
    notice_at_ = now_;
    touch();
}

// -- the project file -----------------------------------------------------------

std::string Session::digest() const { return content_digest(project_); }

void Session::edited() {
    ++edit_serial_;
    markers_stale_ = true;
    touch();
}

bool Session::has_unsaved_changes() const {
    if (unsaved_serial_ == edit_serial_ && unsaved_cache_) {
        return *unsaved_cache_;
    }
    bool changed = false;
    if (recovered_) {
        changed = true;
    } else if (history_.position() != saved_position_) {
        changed = true;
    } else if (changed_outside_history_) {
        // Back where the history stood at the save, with edits it does
        // not hold: the content itself is asked.
        changed = digest() != saved_digest_;
    }
    unsaved_cache_ = changed;
    unsaved_serial_ = edit_serial_;
    return changed;
}

std::string Session::title() const {
    std::string name =
        file_.empty() ? std::string("Untitled") : to_utf8(file_.filename());
    if (has_unsaved_changes()) name += "*";
    return name;
}

void Session::reset_for_project() {
    forget_cycle();
    if (scan_) scan_->cancelled = true;
    scan_.reset();
    scene_.clear();
    tree_.clear();
    history_.clear();
    file_seen_.reset();
    ++project_epoch_;
    missing_found_.reset();
    sizes_checked_.reset();
    records_behind_.clear();
    records_looked_at_.clear();
    file_headers_.clear();
    ++*size_check_;
    object_index_.reset();
    stop_data_.clear();
    covering_.reset();
    preferred_.clear();
    ring_cache_.clear();
    stop_zoom_.reset();
    ruler_dragging_ = false;
    pan_active_ = false;
    right_pan_ = false;
    readout_ = Readout{};
    active_image_ = kNoLayer;
    frame_waiting_.reset();
    warm_.clear();
    held_.clear();
    link_source_ = 0;
    chain_active_ = false;
    chain_anchor_ = 0;
    chain_members_.clear();
    box_anchor_ = 0;
    box_dragging_ = false;
    move_label_ = 0;
    overlay_ = Overlay{};
    menu_.reset();
    move_question_.reset();
    mode_ = Mode::Pan;
    current_class_ =
        project_.classes.empty() ? std::string() : project_.classes.front();
    own_class_ = current_class_;
    class_switched_ = false;
    description_index_ = 0;
    group_label_.clear();
    saved_digest_ = digest();
    saved_position_ = history_.position();
    changed_outside_history_ = false;
    recovered_ = false;
    autosaved_serial_ = edit_serial_ + 1;
    edited();
    autosaved_serial_ = edit_serial_;
}

void Session::new_project() {
    project_ = Project();
    file_.clear();
    reset_for_project();
    say("New project", 3000);
}

Layer* Session::add_layer_for(ImageEntry& image, bool visible) {
    Layer& layer = scene_.add(image.path, image.name, image.group,
                              header_of(image), visible);
    tree_.add_layer(layer.id, image.name, image.group, !layer.placeable);
    // The first image on an empty map: the view goes to it, shown or
    // not. A project opens on its first image, as in the Python app.
    if (scene_.size() == 1) zoom_to_world(layer.bounds);
    return &layer;
}

void Session::layers_from_project() {
    // From the records alone: a project of ten thousand images opens
    // without one of their files being read.
    std::vector<std::pair<LayerId, std::string>> to_check;
    for (const auto& image : project_.images()) {
        const Layer* layer = add_layer_for(*image, false);
        to_check.emplace_back(layer->id, image->path);
    }
    tree_.expand_all(&tree_.root(), false);
    markers_stale_ = true;
    look_for_files(std::move(to_check), true);
}

void Session::look_for_files(
    std::vector<std::pair<LayerId, std::string>> to_check, bool opened) {
    if (to_check.empty()) return;

    // Which files are not where the project says, off this thread.
    const std::uint64_t epoch = project_epoch_;
    auto job = [this, epoch, opened, to_check = std::move(to_check)] {
        std::vector<std::pair<LayerId, bool>> missing;
        missing.reserve(to_check.size());
        for (const auto& [id, path] : to_check) {
            std::error_code error;
            const bool there =
                std::filesystem::exists(from_utf8(path), error) && !error;
            missing.emplace_back(id, !there);
        }
        deliver([this, epoch, opened, missing = std::move(missing)] {
            if (epoch != project_epoch_) return;
            bool any = false;
            std::vector<std::string> paths;
            for (const auto& [id, gone] : missing) {
                Layer* layer = scene_.get(id);
                if (layer == nullptr) continue;
                if (gone) paths.push_back(layer->path);
                if (layer->missing == gone) continue;
                layer->missing = gone;
                any = true;
            }
            if (any) touch();
            // A project just opened: the files beside it are looked at,
            // and the window is told of the ones still not found.
            if (opened) missing_looked_for(std::move(paths));
        });
    };
    if (runner_) {
        runner_(std::move(job));
    } else {
        job();
        pump();
    }
}

bool Session::open_project(const std::filesystem::path& file,
                           std::string* error) {
    // Taken before the read: a save from elsewhere during it must not
    // pass for what this session opened.
    std::optional<FileSeen> seen = file_state(file);
    Project loaded;
    try {
        loaded = load_project(file);
    } catch (const std::exception& problem) {
        if (error != nullptr) *error = problem.what();
        return false;
    }
    project_ = std::move(loaded);
    file_ = file;
    reset_for_project();
    file_seen_ = std::move(seen);
    layers_from_project();
    remember_project(settings_, to_utf8(file));
    char text[512];
    std::snprintf(text, sizeof text, "Opened %s: %d images, %d labels",
                  to_utf8(file.filename()).c_str(),
                  static_cast<int>(project_.image_count()),
                  static_cast<int>(project_.label_count()));
    say(text, 5000);
    return true;
}

bool Session::save_as(const std::filesystem::path& file, std::string* error) {
    try {
        const Json written = save_project(project_, file);
        saved_digest_ = content_digest(project_, &written);
    } catch (const std::exception& problem) {
        if (error != nullptr) *error = problem.what();
        return false;
    }
    // At once: whatever comes next, the file is this session's.
    file_seen_ = file_state(file);
    file_ = file;
    saved_position_ = history_.position();
    changed_outside_history_ = false;
    recovered_ = false;
    ++edit_serial_;
    autosaved_serial_ = edit_serial_;
    discard_recovery();
    remember_project(settings_, to_utf8(file));
    say("Saved " + to_utf8(file.filename()), 3000);
    return true;
}

bool Session::changed_on_disk(const std::filesystem::path& target) {
    if (!file_seen_ || file_.empty()) return false;
    const std::string key = file_key(target);
    if (file_seen_->key != key || key != file_key(file_)) return false;
    // The recovery copy is the app's own to rewrite.
    const std::filesystem::path recovery = recovery_file(settings_);
    if (!recovery.empty() && key == file_key(recovery)) return false;
    return changed_since(target, *file_seen_);
}

void Session::wrote_file(const std::filesystem::path& file) {
    if (file_seen_ && file_seen_->key == file_key(file)) {
        file_seen_ = file_state(file);
    }
}

bool Session::save(std::string* error) {
    if (file_.empty()) {
        if (error != nullptr) *error = "The project has no file yet";
        return false;
    }
    return save_as(file_, error);
}

// -- recovery ---------------------------------------------------------------------

std::filesystem::path Session::recovery_file(const Settings& settings) {
    if (settings.file().empty()) return {};
    return settings.file().parent_path() / "recovery.geolabel";
}

bool Session::autosave() {
    const std::filesystem::path file = recovery_file(settings_);
    if (file.empty() || autosaved_serial_ == edit_serial_) return false;
    autosaved_serial_ = edit_serial_;
    if (!has_unsaved_changes()) return false;
    try {
        std::error_code ignored;
        std::filesystem::create_directories(file.parent_path(), ignored);
        Json data = project_to_json(project_);
        write_json_file(data, file);
        Json about = Json::object();
        about["project"] = to_utf8(file_);
        about["saved_at"] = utc_now();
        std::filesystem::path note = file;
        note += ".about";
        write_json_file(about, note);
    } catch (const std::exception& problem) {
        recovery_not_active(problem.what());
        return false;
    }
    return true;
}

void Session::recovery_not_active(const std::string& reason) {
    if (recovery_warned_) return;
    recovery_warned_ = true;
    say("Auto-save is failing - crash recovery is NOT active (" + reason +
            "). Save your project manually.",
        15000);
}

std::optional<std::filesystem::path> Session::recovery_waiting() const {
    const std::filesystem::path file = recovery_file(settings_);
    std::error_code error;
    if (file.empty() || !std::filesystem::exists(file, error)) {
        return std::nullopt;
    }
    return file;
}

bool Session::open_recovery(const std::filesystem::path& file,
                            std::string* error) {
    Project loaded;
    try {
        loaded = load_project(file);
    } catch (const std::exception& problem) {
        if (error != nullptr) *error = problem.what();
        return false;
    }
    // The project it was a copy of, so Save goes back to that file.
    std::filesystem::path original;
    {
        std::filesystem::path note = file;
        note += ".about";
        std::ifstream in(note, std::ios::binary);
        if (in) {
            std::stringstream text;
            text << in.rdbuf();
            const Json about = Json::parse(text.str(), nullptr, false);
            if (about.is_object() && about.contains("project") &&
                about["project"].is_string()) {
                original = from_utf8(about["project"].get<std::string>());
            }
        }
    }
    project_ = std::move(loaded);
    file_ = original;
    reset_for_project();
    layers_from_project();
    recovered_ = true;      // not what is on disk until it is saved
    edited();
    say("Recovered the unsaved work - save it to keep it", 8000);
    return true;
}

void Session::discard_recovery() {
    const std::filesystem::path file = recovery_file(settings_);
    if (file.empty()) return;
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
    std::filesystem::path note = file;
    note += ".about";
    std::filesystem::remove(note, ignored);
}

// -- images -----------------------------------------------------------------------

int Session::add_images(const std::vector<std::string>& paths,
                        std::string_view group, bool visible,
                        std::vector<std::string>* errors) {
    int added = 0;
    int skipped = 0;
    int plain_by_crs = 0;
    LayerId last = kNoLayer;
    for (const std::string& given : paths) {
        const std::string path = canonical_path(given);
        if (scene_.id_of(path) != kNoLayer) {
            ++skipped;
            continue;
        }
        const auto header =
            read_header_ ? read_header_(path) : std::optional<FileHeader>();
        if (!header) {
            if (errors != nullptr) {
                errors->push_back(base_name(path) + ": cannot be opened as "
                                                    "an image");
            }
            continue;
        }
        ImageEntry& image = project_.add_image(path, stem(path), group,
                                               header->width, header->height);
        take_georeferencing(image, *header);
        const Layer* layer = add_layer_for(image, visible);
        if (!layer->placeable && !header->crs.empty()) ++plain_by_crs;
        last = layer->id;
        ++added;
    }
    if (added > 0) {
        changed_outside_history_ = true;
        edited();
        if (visible && last != kNoLayer) zoom_to_layer(last);
    }
    std::string text;
    if (skipped > 0) {
        text = "Skipped " + std::to_string(skipped) +
               " already loaded image(s)";
    }
    if (plain_by_crs > 0) {
        if (!text.empty()) text += " - ";
        text += plain_by_crs == 1
                    ? "1 image has a local coordinate system and was added "
                      "as a plain picture"
                    : std::to_string(plain_by_crs) +
                          " images have a local coordinate system and were "
                          "added as plain pictures";
    }
    if (!text.empty()) say(text, plain_by_crs > 0 ? 10000 : 3000);
    return added;
}

int Session::add_directory(const std::filesystem::path& folder) {
    std::vector<std::filesystem::path> found;
    std::error_code error;
    for (auto it = std::filesystem::recursive_directory_iterator(
             folder, std::filesystem::directory_options::skip_permission_denied,
             error);
         !error && it != std::filesystem::recursive_directory_iterator();
         it.increment(error)) {
        std::error_code ignored;
        if (it->is_regular_file(ignored) && is_tiff(it->path())) {
            found.push_back(it->path());
        }
    }
    std::sort(found.begin(), found.end());
    if (found.empty()) {
        say("No supported image files found in directory", 5000);
        return 0;
    }
    if (scan_) scan_->cancelled = true;
    auto scan = std::make_shared<Scan>();
    scan->epoch = project_epoch_;
    const std::string root = to_utf8(folder.filename());
    for (const std::filesystem::path& file : found) {
        std::string group = root;
        std::error_code ignored;
        const std::filesystem::path relative =
            std::filesystem::relative(file.parent_path(), folder, ignored);
        if (!ignored && !relative.empty() && relative != ".") {
            std::string below = to_utf8(relative);
            std::replace(below.begin(), below.end(), '\\', '/');
            group += "/" + below;
        }
        scan->files.push_back(canonical_path(to_utf8(file)));
        scan->groups.push_back(std::move(group));
    }
    scan_ = scan;
    touch();

    // Headers are read in batches off this thread; each batch's images
    // join the tree as it lands.
    constexpr size_t kBatch = 24;
    const HeaderReader reader = read_header_;
    for (size_t start = 0; start < scan->files.size(); start += kBatch) {
        const size_t end = std::min(start + kBatch, scan->files.size());
        auto job = [this, scan, reader, start, end] {
            std::vector<std::optional<FileHeader>> headers;
            headers.reserve(end - start);
            for (size_t i = start; i < end; ++i) {
                if (scan->cancelled) return;
                headers.push_back(reader ? reader(scan->files[i])
                                         : std::optional<FileHeader>());
            }
            deliver([this, scan, start, end, headers = std::move(headers)] {
                if (scan->cancelled || scan->epoch != project_epoch_) return;
                for (size_t i = start; i < end; ++i) {
                    const std::string& path = scan->files[i];
                    const auto& header = headers[i - start];
                    ++scan->done;
                    if (!header) {
                        ++scan->failed;
                        continue;
                    }
                    if (scene_.id_of(path) != kNoLayer) continue;
                    ImageEntry& image =
                        project_.add_image(path, stem(path), scan->groups[i],
                                           header->width, header->height);
                    take_georeferencing(image, *header);
                    const Layer* layer = add_layer_for(image, false);
                    if (!layer->placeable && !header->crs.empty()) {
                        ++scan->plain;
                    }
                    ++scan->added;
                }
                changed_outside_history_ = true;
                edited();
                if (scan->done >= static_cast<int>(scan->files.size())) {
                    std::string text =
                        "Loaded " + std::to_string(scan->added) + " of " +
                        std::to_string(scan->files.size()) + " image files";
                    if (scan->plain > 0) {
                        text += " - " + std::to_string(scan->plain) +
                                (scan->plain == 1
                                     ? " image has a local coordinate system "
                                       "and was added as a plain picture"
                                     : " images have a local coordinate "
                                       "system and were added as plain "
                                       "pictures");
                    }
                    say(text, scan->plain > 0 ? 10000 : 5000);
                    if (scan_ == scan) scan_.reset();
                }
            });
        };
        if (runner_) {
            runner_(std::move(job));
        } else {
            job();
        }
    }
    if (!runner_) pump();
    return static_cast<int>(found.size());
}

std::optional<std::pair<int, int>> Session::scan_progress() const {
    if (!scan_) return std::nullopt;
    return std::make_pair(scan_->done.load(),
                          static_cast<int>(scan_->files.size()));
}

void Session::set_layers_visible(const std::vector<LayerId>& ids,
                                 bool visible) {
    bool any = false;
    for (const LayerId id : ids) {
        const Layer* layer = scene_.get(id);
        if (layer == nullptr || layer->visible == visible) continue;
        scene_.set_visible(id, visible);
        any = true;
    }
    if (!any) return;
    markers_stale_ = true;
    touch();
}

void Session::set_layer_visible(LayerId id, bool visible) {
    set_layers_visible({id}, visible);
}

void Session::set_node_checked(TreeNode* node, bool checked) {
    if (node == nullptr) return;
    set_layers_visible(tree_.layers_under(node), checked);
}

std::pair<int, int> Session::removal_count(
    const std::vector<TreeNode*>& nodes) {
    std::unordered_set<LayerId> layers;
    for (const TreeNode* node : nodes) {
        for (const LayerId id : tree_.layers_under(node)) layers.insert(id);
    }
    int labels = 0;
    for (const LayerId id : layers) {
        const Layer* layer = scene_.get(id);
        if (layer == nullptr) continue;
        if (const ImageEntry* image = project_.image(layer->path)) {
            labels += static_cast<int>(image->labels.size());
        }
    }
    return {static_cast<int>(layers.size()), labels};
}

void Session::forget_layer(LayerId id) {
    forget_cycled_layer(id);
    records_looked_at_.erase(id);
    file_headers_.erase(id);
    if (active_image_ == id) active_image_ = kNoLayer;
    if (frame_waiting_ && frame_waiting_->layer == id) frame_waiting_.reset();
    warm_.erase(std::remove(warm_.begin(), warm_.end(), id), warm_.end());
    held_.erase(std::remove(held_.begin(), held_.end(), id), held_.end());
    waterfall_group_.erase(
        std::remove(waterfall_group_.begin(), waterfall_group_.end(), id),
        waterfall_group_.end());
    waterfall_hid_.erase(
        std::remove(waterfall_hid_.begin(), waterfall_hid_.end(), id),
        waterfall_hid_.end());
    for (auto it = stop_data_.begin(); it != stop_data_.end();) {
        it = it->first.first == id ? stop_data_.erase(it) : std::next(it);
    }
    covering_.reset();
}

void Session::remove_nodes(const std::vector<TreeNode*>& nodes) {
    // A node under another node of the list goes with it.
    std::vector<TreeNode*> tops;
    for (TreeNode* node : nodes) {
        if (node == nullptr || !tree_.holds(node)) continue;
        bool covered = false;
        for (const TreeNode* at = node->parent; at != nullptr;
             at = at->parent) {
            if (std::find(nodes.begin(), nodes.end(), at) != nodes.end()) {
                covered = true;
            }
        }
        if (!covered) tops.push_back(node);
    }
    // The groups that go, by their paths in the project.
    std::vector<std::string> groups;
    for (const TreeNode* node : tops) {
        if (!node->is_group) continue;
        std::string group = tree_.project_group(node);
        if (!group.empty()) groups.push_back(std::move(group));
    }
    std::vector<std::string> paths;
    int images = 0;
    int labels = 0;
    for (TreeNode* node : tops) {
        for (const LayerId id : tree_.remove(node)) {
            const Layer* layer = scene_.get(id);
            if (layer == nullptr) continue;
            const std::string path = layer->path;
            forget_layer(id);
            scene_.remove(id);
            if (auto image = project_.remove_image(path)) {
                labels += static_cast<int>(image->labels.size());
                ++images;
            }
            paths.push_back(path);
        }
    }
    // A group's Display Settings go with it - once no image is left under
    // it: one filed there and shown elsewhere goes on being drawn as it
    // was. Its train / validate / test set goes the same way.
    bool settings_dropped = false;
    const auto drop_entries = [&](auto& by_group) {
        for (auto entry = by_group.begin(); entry != by_group.end();) {
            const std::string& key = entry->first;
            const bool removed = std::any_of(
                groups.begin(), groups.end(), [&](const std::string& group) {
                    return at_or_under(key, group);
                });
            const bool in_use =
                removed &&
                std::any_of(project_.images().begin(), project_.images().end(),
                            [&](const std::unique_ptr<ImageEntry>& image) {
                                return at_or_under(image->group, key);
                            });
            if (removed && !in_use) {
                entry = by_group.erase(entry);
                settings_dropped = true;
            } else {
                ++entry;
            }
        }
    };
    drop_entries(project_.display_settings);
    drop_entries(project_.group_splits);
    if (paths.empty()) {
        if (settings_dropped) {
            changed_outside_history_ = true;
            edited();
        }
        tree_.changed();
        touch();
        return;
    }
    // Not undoable: the history becomes that of the images that remain.
    history_.forget_images(paths);
    changed_outside_history_ = true;
    end_gestures_without_a_label();
    edited();
    settle_cycle_after_removal();
    std::string text = "Removed " + std::to_string(images) + " image" +
                       (images == 1 ? "" : "s");
    if (labels > 0) {
        text += " and " + std::to_string(labels) + " label" +
                (labels == 1 ? "" : "s");
    }
    say(text, 5000);
}

void Session::move_node(TreeNode* node, TreeNode* new_parent,
                        std::optional<size_t> position) {
    if (node == nullptr) return;
    // Where each group's settings were filed, before the move.
    std::vector<std::pair<std::string, std::string>> moves;
    const std::string old_path = node->is_group ? tree_.project_group(node)
                                                : std::string();
    if (!tree_.move(node, new_parent, position)) return;
    scene_.set_draw_order(tree_.layer_order());
    markers_stale_ = true;
    const std::vector<LayerId> layers = tree_.layers_under(node);
    for (const LayerId id : layers) {
        Layer* layer = scene_.get(id);
        const TreeNode* row = tree_.node_of(id);
        if (layer == nullptr || row == nullptr) continue;
        const std::string group = tree_.project_group(row->parent);
        if (group == layer->group) continue;
        scene_.set_group(id, group);
        project_.update_image_group(layer->path, group);
    }
    if (node->is_group) {
        const std::string new_path = tree_.project_group(node);
        if (new_path != old_path && !old_path.empty()) {
            moves.emplace_back(old_path, new_path);
            // What the project keeps by group path goes with the group:
            // its Display Settings and its train / validate / test set.
            const auto still_filed = [&](const std::string& path) {
                for (const auto& image : project_.images()) {
                    if (at_or_under(image->group, path)) return true;
                }
                return false;
            };
            move_groups(project_.display_settings, moves, still_filed);
            move_groups(project_.group_splits, moves, still_filed);
        }
    }
    // Another group may draw with other bands or another stretch.
    for (const LayerId id : layers) scene_.pixels_changed(id);
    changed_outside_history_ = true;
    edited();
}

void Session::set_group_location(TreeNode* group, std::string_view location) {
    if (group == nullptr) return;
    std::vector<std::string> paths;
    for (const LayerId id : tree_.layers_under(group)) {
        if (const Layer* layer = scene_.get(id)) paths.push_back(layer->path);
    }
    if (paths.empty()) return;
    EditScope scope;
    scope.images = paths;
    int changed = 0;
    record("Set location", scope, [&] {
        for (const std::string& path : paths) {
            ImageEntry* image = project_.image(path);
            if (image == nullptr || image->location == location) continue;
            image->location = std::string(location);
            ++changed;
        }
    });
    say(location.empty()
            ? "Location cleared on " + std::to_string(changed) + " image(s)"
            : "Location \"" + std::string(location) + "\" set on " +
                  std::to_string(changed) + " image(s)",
        4000);
}

const DisplaySettings& Session::display_of(const Layer& layer) const {
    return resolve(project_.display_settings, layer.group);
}

void Session::set_group_display(
    std::string_view group_path,
    const std::optional<DisplaySettings>& settings, bool as_given) {
    // What each image under the group is drawn with now, to tell which
    // need their pixels read again and which only another lookup table.
    std::vector<std::pair<LayerId, DisplaySettings>> before;
    for (const LayerId id : scene_.order()) {
        const Layer* layer = scene_.get(id);
        if (layer != nullptr && at_or_under(layer->group, group_path)) {
            before.emplace_back(id, display_of(*layer));
        }
    }
    const std::string key(group_path);
    std::optional<DisplaySettings> after = settings;
    if (after && !as_given) {
        // Simply what the group would inherit - from a group above it, or
        // the default - is no entry of its own. The default under a group
        // with settings is said outright: it does not inherit them.
        DisplayByGroup others = project_.display_settings;
        others.erase(key);
        if (*after == resolve(others, group_path)) after.reset();
    }
    const auto own = project_.display_settings.find(key);
    const bool had = own != project_.display_settings.end();
    // Nothing to change is no edit: a look at the window and OK leaves the
    // project as saved as it was.
    if (had ? (after && *after == own->second) : !after) return;
    if (after) {
        project_.display_settings[key] = *after;
    } else {
        project_.display_settings.erase(key);
    }
    for (const auto& [id, was] : before) {
        const Layer* layer = scene_.get(id);
        if (layer == nullptr) continue;
        if (!was.same_read(display_of(*layer))) scene_.pixels_changed(id);
    }
    changed_outside_history_ = true;
    edited();
}

bool Session::set_group_split(std::string_view group_path,
                              std::string_view split) {
    if (!set_split(project_.group_splits, group_path, split)) return false;
    changed_outside_history_ = true;
    edited();
    say(describe_split(group_path, split), 5000);
    return true;
}

std::string Session::group_reference(std::string_view group_path) const {
    for (const LayerId id : scene_.order()) {
        const Layer* layer = scene_.get(id);
        if (layer != nullptr && !layer->missing &&
            at_or_under(layer->group, group_path)) {
            return layer->path;
        }
    }
    return {};
}

std::vector<std::string> Session::missing_images() const {
    std::vector<std::string> missing;
    for (const LayerId id : scene_.order()) {
        const Layer* layer = scene_.get(id);
        if (layer != nullptr && layer->missing) missing.push_back(layer->path);
    }
    return missing;
}

// -- the view ---------------------------------------------------------------------

void Session::zoom_to_layer(LayerId id) {
    const Layer* layer = scene_.get(id);
    if (layer == nullptr || layer->bounds.empty()) return;
    camera_.fit(layer->frame_bounds());
    // Never read yet: the image's rectangle is framed now, and its data
    // once a picture shows where that is - if nothing has moved the view
    // meanwhile.
    frame_waiting_.reset();
    if (layer->fraction_level > whole_level_of(*layer)) {
        frame_waiting_ = FrameWaiting{id, camera_};
    }
    markers_stale_ = true;
    touch();
}

void Session::zoom_to_layer_asked(LayerId id, bool show) {
    if (!waterfall_go_to(id) && show) set_layer_visible(id, true);
    zoom_to_layer(id);
}

void Session::hold_layers(const std::vector<LayerId>& ids) {
    for (const LayerId id : ids) {
        if (scene_.get(id) != nullptr &&
            std::find(held_.begin(), held_.end(), id) == held_.end()) {
            held_.push_back(id);
        }
    }
    touch();
}

void Session::release_layers(const std::vector<LayerId>& ids) {
    const std::unordered_set<LayerId> going(ids.begin(), ids.end());
    held_.erase(std::remove_if(held_.begin(), held_.end(),
                               [&](LayerId id) { return going.count(id) != 0; }),
                held_.end());
    touch();
}

void Session::layer_framed(LayerId id) {
    touch();
    if (!frame_waiting_ || frame_waiting_->layer != id) return;
    const Layer* layer = scene_.get(id);
    if (layer == nullptr || !(camera_ == frame_waiting_->camera)) {
        frame_waiting_.reset();
        return;
    }
    camera_.fit(layer->frame_bounds());
    if (layer->fraction_level > whole_level_of(*layer)) {
        frame_waiting_->camera = camera_;       // a closer measure may follow
    } else {
        frame_waiting_.reset();
    }
    markers_stale_ = true;
}

void Session::zoom_to_world(const Rect& bounds) {
    camera_.fit(bounds);
    frame_waiting_.reset();
    markers_stale_ = true;
    touch();
}

void Session::zoom_to_point(double lon, double lat, double size_m,
                            LayerId layer_id) {
    double x = 0.0, y = 0.0;
    lonlat_to_mercator(lon, lat, x, y);
    if (const Layer* layer = scene_.get(layer_id)) {
        x = layer->x_on(x);
    } else if (x < 0.0) {
        // On the far side of a layer laid across 180 degrees, the place
        // is where that layer is drawn.
        for (const LayerId id : scene_.visible()) {
            const Layer* shown = scene_.get(id);
            if (shown != nullptr && shown->wraps && shown->geo() &&
                shown->bounds.contains(x + kWorldWidth, y)) {
                x += kWorldWidth;
                break;
            }
        }
    }
    // Map metres are stretched by 1 / cos(latitude): the size asked for
    // is on the ground.
    const double radians = lat * 3.14159265358979323846 / 180.0;
    const double half = size_m / std::max(std::cos(radians), 1e-6) / 2.0;
    zoom_to_world({x - half, y - half, x + half, y + half});
}

// -- the user ---------------------------------------------------------------------

std::string Session::user() const { return settings_.text(kUserKey); }

void Session::set_user(std::string_view name) {
    settings_.set_text(kUserKey, clean_user_name(name));
    touch();
}

void Session::set_marker_mode(MarkerMode mode) {
    if (mode == marker_mode_) return;
    marker_mode_ = mode;
    settings_.set_text(kMarkerModeKey, mode == MarkerMode::Dots  ? "dots"
                                       : mode == MarkerMode::One ? "one"
                                                                 : "every");
    markers_stale_ = true;
    touch();
}

}  // namespace geolabeller::view
