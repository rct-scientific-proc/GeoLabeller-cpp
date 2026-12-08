#include "view/session.h"

// Images that are not where, or not what, the project recorded: files
// moved to another machine or folder (found again, or taken out of the
// project), and files cropped since they were labelled (the labels
// re-seated).

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <utility>

#include "core/canonical_path.h"
#include "core/paths.h"

namespace geolabeller::view {

namespace {

// A record without its labels: all a look at a file's header needs, and
// cheap to hand to another thread.
ImageEntry record_of(const ImageEntry& image) {
    ImageEntry record;
    record.path = image.path;
    record.name = image.name;
    record.group = image.group;
    record.original_width = image.original_width;
    record.original_height = image.original_height;
    record.affine = image.affine;
    record.crs_epsg = image.crs_epsg;
    record.crs_wkt = image.crs_wkt;
    return record;
}

bool file_exists(const std::string& path) {
    std::error_code error;
    return std::filesystem::exists(from_utf8(path), error) && !error;
}

std::string count_of(int count) { return std::to_string(count); }

}  // namespace

// -- files that are not at their recorded paths -----------------------------------

std::vector<const ImageEntry*> Session::look_for_missing() {
    std::vector<const ImageEntry*> missing;
    bool any = false;
    for (const auto& image : project_.images()) {
        const bool gone = !file_exists(image->path);
        if (Layer* layer = scene_.by_path(image->path)) {
            if (layer->missing != gone) {
                layer->missing = gone;
                // Found again: its picture is read from the file after all.
                if (!gone) scene_.pixels_changed(layer->id);
                any = true;
            }
        }
        if (gone) missing.push_back(image.get());
    }
    if (any) touch();
    return missing;
}

bool Session::there_now(Layer& layer) {
    if (!layer.missing) return true;
    if (!file_exists(layer.path)) return false;
    // Found again: its picture is read from the file after all.
    layer.missing = false;
    scene_.pixels_changed(layer.id);
    touch();
    return true;
}

std::optional<std::vector<std::string>> Session::take_missing_found() {
    auto found = std::move(missing_found_);
    missing_found_.reset();
    return found;
}

void Session::layer_relocated(const std::string& old_path,
                              const std::string& new_path) {
    Layer* layer = scene_.by_path(old_path);
    if (layer == nullptr) return;
    const LayerId id = layer->id;
    scene_.relocate(id, new_path);
    layer->missing = false;
    scene_.pixels_changed(id);
}

void Session::missing_looked_for(std::vector<std::string> missing) {
    // A project shared with its imagery beside it: found there without a
    // question, as long as the files are the ones the project recorded.
    if (!missing.empty() && !file_.empty() && read_header_) {
        std::vector<std::pair<const ImageEntry*, std::string>> before;
        for (const std::string& path : missing) {
            if (const ImageEntry* image = project_.image(path)) {
                before.emplace_back(image, image->path);
            }
        }
        const int fixed = silently_resolve(
            project_, to_utf8(file_.parent_path()),
            header_verifier(read_header_), {}, 100, &missing);
        if (fixed > 0) {
            for (const auto& [image, old_path] : before) {
                if (image->path != old_path) {
                    layer_relocated(old_path, image->path);
                }
            }
            history_.clear();
            changed_outside_history_ = true;
            object_index_.reset();
            edited();
            say("Relocated " + count_of(fixed) +
                    " image(s) next to the project file - save the project "
                    "to keep the new paths",
                8000);
        }
    }
    // An image found is re-keyed: a path that is still a key is still
    // missing.
    std::vector<std::string> still;
    for (const std::string& path : missing) {
        if (project_.has_image(path)) still.push_back(path);
    }
    if (!still.empty()) {
        missing_found_ = std::move(still);
        touch();
    }
    check_sizes(true);
}

std::pair<int, int> Session::remove_missing_images(
    const std::vector<std::string>& paths) {
    std::vector<std::string> going;
    std::vector<LabelId> labels;
    for (const std::string& path : paths) {
        const ImageEntry* image = project_.image(path);
        if (image == nullptr) continue;
        going.push_back(image->path);
        for (const Label& label : image->labels) labels.push_back(label.id);
    }
    if (going.empty()) return {0, 0};
    EditScope scope;
    scope.labels = labels;
    scope.images = going;
    record("Remove missing images", scope, [&] {
        for (const std::string& path : going) project_.remove_image(path);
    });
    sync_layers_with_project();
    object_index_.reset();
    end_gestures_without_a_label();
    settle_cycle_after_removal();
    edited();
    say("Removed " + count_of(static_cast<int>(going.size())) +
            " missing image(s) and " +
            count_of(static_cast<int>(labels.size())) +
            " label(s) from the project - Ctrl+Z brings them back",
        8000);
    return {static_cast<int>(going.size()), static_cast<int>(labels.size())};
}

std::pair<int, int> Session::relocate_images(
    const std::vector<Resolution>& found) {
    int applied = 0;
    int refused = 0;
    for (const Resolution& resolution : found) {
        if (!resolution.new_path) continue;
        const std::string old_path = canonical_path(resolution.old_path);
        std::error_code ignored;
        const std::string new_path = canonical_path(to_utf8(
            std::filesystem::absolute(from_utf8(*resolution.new_path),
                                      ignored)));
        if (!project_.relocate_image(old_path, new_path)) {
            ++refused;
            continue;
        }
        ++applied;
        layer_relocated(old_path, new_path);
    }
    if (applied == 0 && refused == 0) return {0, 0};
    if (applied > 0) {
        // Steps name an image by its old path, and its labels are in the
        // project under the new one: nothing a step holds can be put back
        // in the right place, so the history starts again.
        history_.clear();
        changed_outside_history_ = true;
        object_index_.reset();
        edited();
    }
    say("Relocated " + count_of(applied) + " image(s)" +
            (refused > 0 ? " (" + count_of(refused) + " could not be applied)"
                         : std::string()) +
            " - save the project to keep the new paths",
        8000);
    // A file found may be a cropped copy of the one that was labelled.
    if (applied > 0) check_sizes(true);
    return {applied, refused};
}

// -- files cropped since they were labelled -----------------------------------------

std::vector<std::string> Session::images_with_recorded_size() const {
    std::vector<std::string> paths;
    for (const auto& image : project_.images()) {
        if (image->original_width != 0) paths.push_back(image->path);
    }
    return paths;
}

std::vector<ReseatPlan> Session::plan_reseat_of(
    const std::vector<std::string>& paths) {
    std::vector<ReseatPlan> plans;
    plans.reserve(paths.size());
    for (const std::string& path : paths) {
        const ImageEntry* image = project_.image(path);
        if (image == nullptr) continue;
        plans.push_back(plan_reseat(
            *image, read_header_ ? read_header_(image->path)
                                 : std::optional<FileHeader>()));
    }
    return plans;
}

void Session::plan_reseat_later(
    std::vector<std::string> paths,
    std::function<void(std::vector<ReseatPlan>)> then) {
    using Headers = std::vector<std::pair<std::string, std::optional<FileHeader>>>;
    const std::uint64_t epoch = project_epoch_;
    auto job = [this, epoch, read = read_header_, paths = std::move(paths),
                then = std::move(then)]() mutable {
        Headers headers;
        headers.reserve(paths.size());
        for (std::string& path : paths) {
            std::optional<FileHeader> header;
            if (read) header = read(path);
            headers.emplace_back(std::move(path), std::move(header));
        }
        deliver([this, epoch, headers = std::move(headers),
                 then = std::move(then)] {
            if (epoch != project_epoch_) return;
            // The plans on the thread that owns the project: a regrid and
            // the labels' consensus go through PROJ.
            std::vector<ReseatPlan> plans;
            plans.reserve(headers.size());
            for (const auto& [path, header] : headers) {
                if (const ImageEntry* image = project_.image(path)) {
                    plans.push_back(plan_reseat(*image, header));
                }
            }
            then(std::move(plans));
        });
    };
    if (runner_) {
        runner_(std::move(job));
    } else {
        job();
        pump();
    }
}

std::vector<ImageEntry> Session::records_of(
    const std::vector<std::string>& paths) const {
    std::vector<ImageEntry> records;
    records.reserve(paths.size());
    for (const std::string& path : paths) {
        if (const ImageEntry* image = project_.image(path)) {
            records.push_back(record_of(*image));
        }
    }
    return records;
}

void Session::apply_reseat_plans(std::vector<ReseatPlan>& plans) {
    std::vector<ReseatPlan*> applying;
    std::vector<std::string> images;
    std::vector<LabelId> labels;
    for (ReseatPlan& plan : plans) {
        const ImageEntry* image = project_.image(plan.path);
        if (!plan.changes() || image == nullptr) continue;
        applying.push_back(&plan);
        images.push_back(image->path);
        for (const Label& label : image->labels) labels.push_back(label.id);
    }
    if (!applying.empty()) {
        const auto change = [&] {
            for (ReseatPlan* plan : applying) {
                plan->memory_moved += apply_reseat(project_, *plan);
            }
        };
        if (!labels.empty()) {
            EditScope scope;
            scope.labels = labels;
            scope.images = images;
            // The old review memory moves with the images (apply_reseat).
            scope.lists = {ProjectList::ModelReview};
            record("Re-seat labels", scope, change);
        } else {
            // Records only - unlabelled images brought up to date with
            // their files: nothing the user did, so not a step for undo
            // to take in place of their last edit.
            change();
            changed_outside_history_ = true;
        }
        sync_layers_with_project();
        object_index_.reset();
        edited();
    }
    say(reseat_summary(plans), 10000);
}

void Session::check_sizes(bool labelled_only) {
    const std::uint64_t token = ++*size_check_;
    sizes_checked_.reset();
    if (!read_header_) return;
    std::vector<ImageEntry> records;
    for (const auto& image : project_.images()) {
        if (image->original_width == 0 ||
            (labelled_only && image->labels.empty())) {
            continue;
        }
        records.push_back(record_of(*image));
    }
    if (records.empty()) return;

    const std::uint64_t epoch = project_epoch_;
    auto job = [this, epoch, token, labelled_only, newest = size_check_,
                read = read_header_, records = std::move(records)] {
        std::vector<std::string> paths;
        for (const ImageEntry& record : records) {
            if (newest->load() != token) return;
            const std::optional<FileHeader> header = read(record.path);
            if (!header) continue;
            if (!matches_record(record,
                                header_of(header->width, header->height,
                                          header->affine, header->crs))) {
                paths.push_back(record.path);
            }
        }
        deliver([this, epoch, token, labelled_only,
                 paths = std::move(paths)]() mutable {
            if (epoch != project_epoch_ || size_check_->load() != token) {
                return;
            }
            sizes_checked_ = SizesChecked{std::move(paths), labelled_only};
            touch();
        });
    };
    if (runner_) {
        runner_(std::move(job));
    } else {
        job();
        pump();
    }
}

// A layer's file has been read from, well or not. A file that is not as
// the project recorded it - cropped since, or written again on another
// grid - is drawn as it is: the layer was made from the record without
// opening the file, and reads laid out by the record miss a file of
// another shape. The labels stay where they are on the ground.
//
// An unlabelled image has its record brought up to date as well - left
// with its old record, an image labelled after this would have those
// labels moved off their objects by the next re-seat. A labelled one is
// the offer's after opening, or the command's.
void Session::check_record_on_read(LayerId id) {
    if (!read_header_ || !records_looked_at_.insert(id).second) return;
    const Layer* layer = scene_.get(id);
    if (layer == nullptr) return;
    const ImageEntry* image = project_.image(layer->path);
    if (image == nullptr || image->original_width == 0) return;
    const std::uint64_t epoch = project_epoch_;
    auto job = [this, epoch, id, read = read_header_,
                record = record_of(*image)] {
        const std::optional<FileHeader> header = read(record.path);
        if (!header) {
            // Not there, or not an image: looked at again when it is.
            deliver([this, epoch, id] {
                if (epoch == project_epoch_) records_looked_at_.erase(id);
            });
            return;
        }
        if (matches_record(record, header_of(header->width, header->height,
                                             header->affine, header->crs))) {
            return;
        }
        deliver([this, epoch, id, path = record.path, header = *header] {
            if (epoch == project_epoch_) follow_file(id, path, header);
        });
    };
    if (runner_) {
        runner_(std::move(job));
    } else {
        job();
        pump();
    }
}

void Session::follow_file(LayerId id, const std::string& path,
                          const FileHeader& header) {
    const Layer* layer = scene_.get(id);
    const ImageEntry* image = project_.image(path);
    if (layer == nullptr || image == nullptr ||
        scene_.by_path(image->path) != layer) {
        return;
    }
    file_headers_[id] = header;
    scene_.rehead(id, header);
    markers_stale_ = true;
    // Labelled meanwhile: no longer something done without asking.
    if (image->labels.empty()) records_behind_.push_back(path);
    touch();
}

std::vector<std::string> Session::take_records_behind() {
    return std::exchange(records_behind_, {});
}

std::optional<Session::SizesChecked> Session::take_sizes_checked() {
    auto checked = std::move(sizes_checked_);
    sizes_checked_.reset();
    return checked;
}

}  // namespace geolabeller::view
