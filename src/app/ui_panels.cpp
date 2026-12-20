// The panels beside the map: the layer tree, the labelled images, the
// waypoints and the hard negative sources.

#include <algorithm>
#include <cstdio>
#include <unordered_map>

#include "app/ui.h"
#include "core/goto_location.h"
#include "core/group_splits.h"
#include "core/paths.h"

namespace geolabeller::app {

using view::CheckState;
using view::LayerId;
using view::TreeNode;

namespace {

constexpr const char* kNodePayload = "GEOLABELLER_NODE";
// A group's right-click menu of the sets its images may be for.
constexpr const char* kSplitMenu = "Train / Validate / Test";
constexpr ImU32 kLinkedObject = IM_COL32(100, 160, 215, 255);    // steel blue
constexpr ImU32 kSingleObject = IM_COL32(120, 165, 240, 255);    // cornflower

std::string thousands(size_t value) {
    std::string digits = std::to_string(value);
    for (int at = static_cast<int>(digits.size()) - 3; at > 0; at -= 3) {
        digits.insert(static_cast<size_t>(at), ",");
    }
    return digits;
}

// A check box that also shows "some of them": what a group with a few of
// its images on looks like.
bool tristate(const char* id, CheckState state) {
    bool checked = state == CheckState::On;
    if (state == CheckState::Partly) {
        ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
    }
    const bool clicked = ImGui::Checkbox(id, &checked);
    if (state == CheckState::Partly) ImGui::PopItemFlag();
    return clicked;
}

size_t index_in_parent(const TreeNode* node) {
    if (node == nullptr || node->parent == nullptr) return 0;
    const auto& siblings = node->parent->children;
    for (size_t i = 0; i < siblings.size(); ++i) {
        if (siblings[i].get() == node) return i;
    }
    return siblings.size();
}

}  // namespace

// -- Layers ---------------------------------------------------------------------------

void Ui::layers_panel() {
    if (!ImGui::Begin("Layers")) {
        ImGui::End();
        return;
    }
    view::Tree& tree = session_.tree();
    const view::Scene& scene = session_.scene();
    tree.recount(scene);
    ImGui::TextDisabled("%s images, %s shown", thousands(scene.size()).c_str(),
                        thousands(scene.visible_count()).c_str());
    ImGui::Separator();

    ImGui::BeginChild("##rows");
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
    const std::vector<view::Tree::Row>& rows = tree.rows();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()), ImGui::GetFrameHeightWithSpacing());
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            layer_row(rows[static_cast<size_t>(i)]);
        }
    }
    clipper.End();
    ImGui::PopStyleVar();

    // The room below the rows: a click there selects nothing, a drop
    // there files a row under no group, a right click offers a new group.
    const ImVec2 room = ImGui::GetContentRegionAvail();
    ImGui::InvisibleButton("##below", ImVec2(std::max(room.x, 1.0f),
                                             std::max(room.y, 24.0f)),
                           ImGuiButtonFlags_MouseButtonLeft |
                               ImGuiButtonFlags_MouseButtonRight);
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) tree.clear_selection();
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        menu_node_ = nullptr;
        row_menu_fresh_ = true;
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload =
                ImGui::AcceptDragDropPayload(kNodePayload)) {
            TreeNode* dragged = *static_cast<TreeNode* const*>(payload->Data);
            after_rows_.push_back([this, dragged] { move_nodes(dragged, nullptr); });
        }
        ImGui::EndDragDropTarget();
    }

    layer_row_menu();
    ImGui::EndChild();
    ImGui::End();

    std::vector<Then> actions;
    actions.swap(after_rows_);
    for (const Then& action : actions) action();
}

void Ui::layer_row(const view::Tree::Row& row) {
    TreeNode* node = row.node;
    view::Tree& tree = session_.tree();
    const view::Scene& scene = session_.scene();
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::PushID(node);
    const float step = ImGui::GetFontSize() * 0.9f;
    const float indent = static_cast<float>(row.depth) * step;
    if (indent > 0.0f) ImGui::Indent(indent);

    // Fold and unfold.
    const float side = ImGui::GetFrameHeight();
    if (node->is_group) {
        if (ImGui::ArrowButton("##fold",
                               node->expanded ? ImGuiDir_Down : ImGuiDir_Right)) {
            after_rows_.push_back([this, node] {
                if (!session_.tree().holds(node)) return;
                node->expanded = !node->expanded;
                session_.tree().changed();
            });
        }
    } else {
        ImGui::Dummy(ImVec2(side, side));
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);

    // Shown or not: a group shows or hides everything under it.
    const CheckState state = view::Tree::check_state(*node, scene);
    if (tristate("##shown", state)) {
        const bool on = state != CheckState::On;
        after_rows_.push_back([this, node, on] {
            if (session_.tree().holds(node)) session_.set_node_checked(node, on);
        });
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);

    const view::Layer* layer = node->is_group ? nullptr : scene.get(node->layer);
    std::string text = node->name;
    if (node->is_group) {
        text += "  (" + std::to_string(node->shown_count) + "/" +
                std::to_string(node->layer_count) + ")";
        // The set its images are for, its own or a group's above it.
        if (!node->nongeo_root && !session_.project().group_splits.empty()) {
            const std::string split = split_of(session_.project().group_splits,
                                               tree.project_group(node));
            if (!split.empty()) {
                text += "  [" + std::string(split_title(split)) + "]";
            }
        }
    } else if (layer != nullptr && layer->missing) {
        text += "  (not found)";
    }
    const bool cycled = layer != nullptr && layer->id == session_.cycle_shown();
    int pushed = 0;
    if (layer != nullptr && layer->missing) {
        ImGui::PushStyleColor(ImGuiCol_Text,
                              ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ++pushed;
    } else if (cycled) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 220, 110, 255));
        ++pushed;
    }
    const bool clicked = ImGui::Selectable(
        text.c_str(), node->selected,
        ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0.0f, side));
    if (pushed > 0) ImGui::PopStyleColor(pushed);
    if (clicked) {
        if (io.KeyCtrl) {
            tree.toggle_selected(node);
        } else if (io.KeyShift) {
            tree.select_range(node);
        } else {
            tree.select_only(node);
        }
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            after_rows_.push_back([this, node] {
                if (!session_.tree().holds(node)) return;
                if (node->is_group) {
                    node->expanded = !node->expanded;
                    session_.tree().changed();
                } else {
                    session_.zoom_to_layer_asked(node->layer);
                }
            });
        }
    }
    if (layer != nullptr) ImGui::SetItemTooltip("%s", layer->path.c_str());
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        if (!node->selected) tree.select_only(node);
        menu_node_ = node;
        row_menu_fresh_ = true;
    }
    if (node == script_row_) {
        // A script's right click on this row: the pointer goes to the row
        // on one frame, and the menu opens on the next, where it is.
        const ImVec2 low = ImGui::GetItemRectMin();
        const ImVec2 here(low.x + ImGui::GetFontSize() * 2.0f,
                          low.y + side * 0.5f);
        if (script_pointer_.x != here.x || script_pointer_.y != here.y) {
            script_pointer_ = here;
        } else {
            menu_node_ = node;
            row_menu_fresh_ = true;
            script_row_ = nullptr;
        }
    }

    // Dragged to another group, or to a place among its rows.
    if (!node->nongeo_root && ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload(kNodePayload, &node, sizeof node);
        const size_t picked = node->selected ? tree.selection().size() : 1;
        if (picked > 1) {
            ImGui::Text("%s and %d more", node->name.c_str(),
                        static_cast<int>(picked) - 1);
        } else {
            ImGui::TextUnformatted(node->name.c_str());
        }
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload =
                ImGui::AcceptDragDropPayload(kNodePayload)) {
            TreeNode* dragged = *static_cast<TreeNode* const*>(payload->Data);
            after_rows_.push_back([this, dragged, node] {
                move_nodes(dragged, node);
            });
        }
        ImGui::EndDragDropTarget();
    }

    if (indent > 0.0f) ImGui::Unindent(indent);
    ImGui::PopID();
}

void Ui::move_nodes(TreeNode* dragged, TreeNode* onto) {
    view::Tree& tree = session_.tree();
    if (!tree.holds(dragged) || (onto != nullptr && !tree.holds(onto))) return;
    // The whole selection goes when the row dragged is part of it.
    std::vector<TreeNode*> moving;
    if (dragged->selected) {
        moving = tree.selection();
        // Not a row under another row that is going anyway.
        moving.erase(std::remove_if(moving.begin(), moving.end(),
                                    [&](const TreeNode* node) {
                                        for (const TreeNode* up = node->parent;
                                             up != nullptr; up = up->parent) {
                                            if (up->selected) return true;
                                        }
                                        return false;
                                    }),
                     moving.end());
    } else {
        moving.push_back(dragged);
    }
    // Onto a group: into it, at its end. Onto an image: into its group,
    // before it. Onto the room below: under no group.
    TreeNode* parent = nullptr;
    std::optional<size_t> position;
    if (onto != nullptr && onto->is_group) {
        parent = onto;
    } else if (onto != nullptr) {
        parent = onto->parent;
        position = index_in_parent(onto);
    }
    for (TreeNode* node : moving) {
        if (node == onto) continue;
        session_.move_node(node, parent, position);
        if (position) position = index_in_parent(node) + 1;
    }
    if (parent != nullptr && parent->is_group && !parent->expanded) {
        parent->expanded = true;
        tree.changed();
    }
}

void Ui::remove_nodes(std::vector<TreeNode*> nodes) {
    view::Tree& tree = session_.tree();
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(),
                               [&](const TreeNode* node) {
                                   return !tree.holds(node) || node->nongeo_root;
                               }),
                nodes.end());
    if (nodes.empty()) return;
    const auto [images, labels] = session_.removal_count(nodes);
    // Removal is a project deletion, so the question says what really
    // goes. One image with no labels is removed without asking.
    if (images <= 1 && labels == 0) {
        session_.remove_nodes(nodes);
        return;
    }
    std::string text = images > 1
                           ? "Remove " + std::to_string(images) +
                                 " image(s) from the project?"
                           : std::string("Remove this image from the project?");
    if (labels > 0) {
        text += "\n\n" + std::to_string(labels) + " label(s) on " +
                (images > 1 ? "them" : "it") + " will be deleted.";
    } else {
        text += "\n\nNo labels will be deleted.";
    }
    ask("Remove from Project", text, "Yes", "No", [this, nodes] {
        std::vector<TreeNode*> still;
        for (TreeNode* node : nodes) {
            if (session_.tree().holds(node)) still.push_back(node);
        }
        session_.remove_nodes(still);
    });
}

void Ui::layer_row_menu() {
    if (row_menu_fresh_) {
        row_menu_fresh_ = false;
        ImGui::OpenPopup("##row_menu");
    }
    if (!ImGui::BeginPopup("##row_menu")) return;
    view::Tree& tree = session_.tree();
    TreeNode* node = tree.holds(menu_node_) ? menu_node_ : nullptr;

    if (menu_item("New Group")) {
        prompt("New Group", "Group name:", "", false,
               [this](const std::string& name) {
                   if (name.empty()) return;
                   session_.tree().add_group(name);
                   session_.tree().changed();
               });
    }

    const std::vector<TreeNode*> selected = tree.selection();
    std::vector<LayerId> selected_layers;
    for (const TreeNode* picked : selected) {
        if (!picked->is_group) selected_layers.push_back(picked->layer);
    }
    if (selected.size() > 1 && !selected_layers.empty()) {
        // Several rows picked: what is done to all of them.
        ImGui::Separator();
        if (menu_item("Turn on layers")) {
            session_.set_layers_visible(selected_layers, true);
        }
        if (menu_item("Turn off layers")) {
            session_.set_layers_visible(selected_layers, false);
        }
        ImGui::Separator();
        if (menu_item("Remove")) remove_nodes(selected);
        ImGui::EndPopup();
        return;
    }

    if (node != nullptr && !node->is_group) {
        ImGui::Separator();
        if (menu_item("Zoom to Layer")) {
            session_.zoom_to_layer_asked(node->layer);
        }
    }
    if (node != nullptr && node->is_group) {
        ImGui::Separator();
        if (menu_item("Select all children")) {
            session_.set_node_checked(node, true);
        }
        if (menu_item("Unselect all children")) {
            session_.set_node_checked(node, false);
        }
        ImGui::Separator();
        if (menu_item("Expand All")) tree.expand_all(node, true);
        if (menu_item("Collapse All")) tree.expand_all(node, false);
        if (!node->nongeo_root) {
            ImGui::Separator();
            if (menu_item("Set Location...")) {
                // What the group's images say now, when they agree.
                std::string current;
                bool first = true;
                for (const LayerId id : tree.layers_under(node)) {
                    const view::Layer* layer = session_.scene().get(id);
                    const ImageEntry* image =
                        layer ? session_.project().image(layer->path) : nullptr;
                    if (image == nullptr) continue;
                    if (first) {
                        current = image->location;
                        first = false;
                    } else if (image->location != current) {
                        current.clear();
                        break;
                    }
                }
                prompt("Set Location",
                       "Location for every image in '" + node->name +
                           "' (empty clears it):",
                       current, false, [this, node](const std::string& text) {
                           if (session_.tree().holds(node)) {
                               session_.set_group_location(node, text);
                           }
                       });
            }
            ImGui::SetItemTooltip(
                "Tag every image in this group with a location string (e.g. "
                "\"New York Area\"); stored in the project and carried into "
                "the HDF5 export.");
            const std::string path = tree.project_group(node);
            if (!path.empty() && menu_item("Display Settings...")) {
                display_settings(path);
            }
            if (!path.empty() && begin_menu(kSplitMenu)) {
                // Ticked: what applies to the group, its own choice or the
                // one it takes from a group above it - which the last line
                // then names.
                const GivenSplit given =
                    resolve_split(session_.project().group_splits, path);
                const std::string_view current =
                    is_split(given.split) ? std::string_view(given.split)
                                          : kSplitNone;
                for (const std::string_view choice : kSplitChoices) {
                    if (choice == kSplitNone) ImGui::Separator();
                    if (menu_item(std::string(split_title(choice)).c_str(),
                                  nullptr, choice == current)) {
                        session_.set_group_split(path, choice);
                    }
                }
                if (current != kSplitNone && given.group != path) {
                    ImGui::Separator();
                    ImGui::TextDisabled("Set by \"%s\"", given.group.c_str());
                }
                ImGui::EndMenu();
            }
        }
        ImGui::Separator();
        if (menu_item("Preload Group")) preload_group(node);
        ImGui::SetItemTooltip(
            "Read a picture of every image in this group now and keep it in "
            "memory, so each is drawn at once when it is shown");
        if (menu_item("Free Group")) free_group(node);
        ImGui::SetItemTooltip(
            "Let go of the memory this group's images hold; they are read "
            "again when next shown");
    }
    if (node != nullptr && !node->nongeo_root) {
        ImGui::Separator();
        if (menu_item("Remove")) remove_nodes({node});
    }
    ImGui::EndPopup();
}

// -- Preload Group, Free Group ------------------------------------------------------

void Ui::preload_group(TreeNode* group) {
    const view::Scene& scene = session_.scene();
    const std::vector<LayerId> ids = session_.tree().layers_under(group);
    std::vector<LayerId> waiting;
    for (const LayerId id : ids) {
        const view::Layer* layer = scene.get(id);
        if (layer != nullptr && !layer->missing &&
            !renderer_.has_picture(*layer)) {
            waiting.push_back(id);
        }
    }
    // Held from now on, the ones already read too: a picture in memory
    // only by chance would be the first to go when memory ran short.
    session_.hold_layers(ids);
    if (waiting.empty()) {
        message("Preload Group", "All layers in this group are already loaded.");
        return;
    }
    debug("Preloading " + std::to_string(waiting.size()) + " image(s) of '" +
          group->name + "'");
    if (preloading_) {
        // A second group asked for while the first is still being read.
        for (const LayerId id : waiting) {
            if (std::find(preloading_->waiting.begin(),
                          preloading_->waiting.end(),
                          id) == preloading_->waiting.end()) {
                preloading_->waiting.push_back(id);
                ++preloading_->total;
            }
        }
    } else {
        preloading_ = Preloading{waiting, waiting.size(), {}};
    }
}

void Ui::cancel_preload() {
    if (!preloading_) return;
    // What is read stays, and stays held; the rest is not read ahead.
    const size_t total = preloading_->total;
    const size_t read = total - preloading_->waiting.size();
    session_.release_layers(preloading_->waiting);
    preloading_.reset();
    session_.say("Preloading cancelled: " + std::to_string(read) + " of " +
                     std::to_string(total) + " image(s) read",
                 6000);
    debug("Preloading cancelled at " + std::to_string(read) + " of " +
          std::to_string(total));
}

void Ui::free_group(TreeNode* group) {
    const std::vector<LayerId> ids = session_.tree().layers_under(group);
    session_.release_layers(ids);
    std::vector<LayerId> loaded;
    for (const LayerId id : ids) {
        if (renderer_.holds(id)) loaded.push_back(id);
    }
    if (preloading_) {
        // Reading ahead for these stops here.
        auto& waiting = preloading_->waiting;
        for (const LayerId id : ids) {
            const auto found = std::find(waiting.begin(), waiting.end(), id);
            if (found != waiting.end()) {
                waiting.erase(found);
                --preloading_->total;
            }
        }
        if (waiting.empty()) preloading_.reset();
    }
    if (loaded.empty()) {
        message("Free Group", "No loaded layers to free in this group.");
        return;
    }
    // What is on screen is read again as it is drawn, and a read that
    // fails again is said again.
    for (const LayerId id : loaded) {
        renderer_.forget(id);
        load_failed_said_.erase(id);
    }
    debug("Freed " + std::to_string(loaded.size()) + " image(s) of '" +
          group->name + "'");
    message("Free Group", "Freed pixel data for " +
                              std::to_string(loaded.size()) + " layer(s).");
}

void Ui::preload_housekeeping() {
    if (!preloading_) return;
    const view::Scene& scene = session_.scene();
    auto& waiting = preloading_->waiting;
    std::vector<std::string>& failed = preloading_->failed;
    waiting.erase(
        std::remove_if(waiting.begin(), waiting.end(),
                       [&](LayerId id) {
                           // Read, or no longer there to read.
                           const view::Layer* layer = scene.get(id);
                           if (layer == nullptr || layer->missing) return true;
                           if (!renderer_.has_picture(*layer)) return false;
                           // The count runs to the end whatever happened:
                           // what did not load is kept to be said.
                           if (renderer_.picture_failed(*layer)) {
                               failed.push_back(to_utf8(
                                   from_utf8(layer->path).filename()));
                           }
                           return true;
                       }),
        waiting.end());
    if (!waiting.empty()) return;
    const size_t total = preloading_->total;
    const std::vector<std::string> not_read = std::move(preloading_->failed);
    preloading_.reset();
    if (not_read.empty()) {
        session_.say("Preloaded " + std::to_string(total) + " image(s)", 4000);
        debug("Preloaded " + std::to_string(total) + " image(s)");
        return;
    }
    std::string names;
    for (size_t i = 0; i < not_read.size() && i < 3; ++i) {
        if (i > 0) names += ", ";
        names += not_read[i];
    }
    if (not_read.size() > 3) {
        names += " and " + std::to_string(not_read.size() - 3) + " more";
    }
    const std::string said =
        std::to_string(total - not_read.size()) + " of " +
        std::to_string(total) + " layers preloaded - " +
        std::to_string(not_read.size()) + " failed (" + names + ")";
    session_.say(said, 10000);
    debug(said);
}

// -- Labeled Images -----------------------------------------------------------------

void Ui::rebuild_labeled_rows() {
    labeled_serial_ = session_.edit_serial();
    labeled_rows_.clear();
    const Project& project = session_.project();
    const view::Scene& scene = session_.scene();

    // One group per linked object, in the order its first label is met.
    struct Group {
        std::string object_id;
        std::vector<LabeledRow> labels;
    };
    std::vector<Group> groups;
    std::unordered_map<std::string, size_t> group_of;
    for (const auto& image : project.images()) {
        const LayerId layer = scene.id_of(image->path);
        for (const Label& label : image->labels) {
            auto found = group_of.find(label.object_id);
            if (found == group_of.end()) {
                found = group_of.emplace(label.object_id, groups.size()).first;
                groups.push_back({label.object_id, {}});
            }
            LabeledRow row;
            row.label = label.id;
            row.layer = layer;
            row.object_id = label.object_id;
            row.text = "#" + std::to_string(label.id) + ": " + image->name +
                       " [" + label.class_name + "]";
            if (label.length_m || label.width_m) {
                char size[64];
                char length[24] = "?";
                char width[24] = "?";
                if (label.length_m) {
                    std::snprintf(length, sizeof length, "%.1f", *label.length_m);
                }
                if (label.width_m) {
                    std::snprintf(width, sizeof width, "%.1f", *label.width_m);
                }
                std::snprintf(size, sizeof size,
                              "  \xE2\x80\xA2  %s\xC3\x97%s m", length, width);
                row.text += size;
            }
            char place[96];
            if (label.lon && label.lat) {
                std::snprintf(place, sizeof place, "Lon: %.6f, Lat: %.6f",
                              *label.lon, *label.lat);
            } else {
                std::snprintf(place, sizeof place, "No ground position recorded");
            }
            row.tooltip = "Label #" + std::to_string(label.id) + " on " +
                          image->path + "\n" + place;
            groups[found->second].labels.push_back(std::move(row));
        }
    }
    for (Group& group : groups) {
        LabeledRow head;
        head.object = true;
        head.object_id = group.object_id;
        head.count = static_cast<int>(group.labels.size());
        head.text = "Object: " + group.object_id.substr(0, 8) + "... (" +
                    std::to_string(head.count) + ")";
        head.first = labeled_rows_.size() + 1;
        head.last = head.first + group.labels.size();
        labeled_rows_.push_back(std::move(head));
        for (LabeledRow& row : group.labels) {
            labeled_rows_.push_back(std::move(row));
        }
    }
    labeled_fold_changed_ = true;
}

void Ui::labeled_panel() {
    if (front_tab_frames_ == 2) ImGui::SetNextWindowFocus();
    if (!ImGui::Begin("Labeled Images")) {
        ImGui::End();
        return;
    }
    if (session_.edit_serial() != labeled_serial_) rebuild_labeled_rows();
    if (labeled_fold_changed_) {
        labeled_fold_changed_ = false;
        labeled_visible_.clear();
        for (size_t i = 0; i < labeled_rows_.size(); ++i) {
            const LabeledRow& row = labeled_rows_[i];
            if (row.object) {
                labeled_visible_.push_back(i);
                if (labeled_folded_.count(row.object_id) != 0) {
                    i = row.last - 1;       // its labels are out of sight
                }
            } else {
                labeled_visible_.push_back(i);
            }
        }
    }
    const view::Scene& scene = session_.scene();
    ImGui::TextDisabled("%s labels",
                        thousands(session_.project().label_count()).c_str());
    ImGui::Separator();
    ImGui::BeginChild("##labeled");
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
    const float side = ImGui::GetFrameHeight();
    const float inner = ImGui::GetStyle().ItemInnerSpacing.x;
    std::vector<Then> actions;
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(labeled_visible_.size()),
                  ImGui::GetFrameHeightWithSpacing());
    while (clipper.Step()) {
        for (int at = clipper.DisplayStart; at < clipper.DisplayEnd; ++at) {
            const size_t index = labeled_visible_[static_cast<size_t>(at)];
            const LabeledRow& row = labeled_rows_[index];
            ImGui::PushID(static_cast<int>(index));
            if (row.object) {
                const bool folded = labeled_folded_.count(row.object_id) != 0;
                if (ImGui::ArrowButton("##fold",
                                       folded ? ImGuiDir_Right : ImGuiDir_Down)) {
                    if (folded) {
                        labeled_folded_.erase(row.object_id);
                    } else {
                        labeled_folded_.insert(row.object_id);
                    }
                    labeled_fold_changed_ = true;
                }
                ImGui::SameLine(0.0f, inner);
                // Ticked while any of its images is shown.
                std::vector<LayerId> layers;
                bool any = false;
                for (size_t i = row.first; i < row.last; ++i) {
                    const LayerId id = labeled_rows_[i].layer;
                    layers.push_back(id);
                    const view::Layer* layer = scene.get(id);
                    any = any || (layer != nullptr && layer->visible);
                }
                bool ticked = any;
                if (ImGui::Checkbox("##shown", &ticked)) {
                    actions.push_back([this, layers, ticked] {
                        session_.set_layers_visible(layers, ticked);
                    });
                }
                ImGui::SameLine(0.0f, inner);
                ImGui::PushStyleColor(ImGuiCol_Text, row.count > 1
                                                         ? kLinkedObject
                                                         : kSingleObject);
                ImGui::Selectable(row.text.c_str(), false, 0, ImVec2(0.0f, side));
                ImGui::PopStyleColor();
                if (ImGui::BeginPopupContextItem("##object_menu")) {
                    if (row.first < row.last) {
                        // The object's first label, revealed.
                        const LabelId first = labeled_rows_[row.first].label;
                        if (ImGui::MenuItem("Zoom to Label")) {
                            actions.push_back([this, first] {
                                session_.reveal_label(first);
                            });
                        }
                        ImGui::Separator();
                    }
                    // The whole object as a training set of its own.
                    if (!row.object_id.empty()) {
                        if (ImGui::MenuItem("Export Object Snippets...")) {
                            const std::string object_id = row.object_id;
                            actions.push_back([this, object_id] { export_h5({object_id}); });
                        }
                        ImGui::SetItemTooltip(
                            "Export the true-positive snippets for this object from "
                            "every image it appears in.");
                        ImGui::Separator();
                    }
                    if (ImGui::MenuItem("Select all")) {
                        actions.push_back([this, layers] {
                            session_.set_layers_visible(layers, true);
                        });
                    }
                    if (ImGui::MenuItem("Unselect all")) {
                        actions.push_back([this, layers] {
                            session_.set_layers_visible(layers, false);
                        });
                    }
                    ImGui::EndPopup();
                }
            } else {
                ImGui::Indent(side);
                const view::Layer* layer = scene.get(row.layer);
                bool shown = layer != nullptr && layer->visible;
                const LayerId id = row.layer;
                const LabelId label = row.label;
                if (ImGui::Checkbox("##shown", &shown)) {
                    actions.push_back([this, id, shown] {
                        session_.set_layer_visible(id, shown);
                    });
                }
                ImGui::SameLine(0.0f, inner);
                if (ImGui::Selectable(row.text.c_str(),
                                      labeled_selected_ == label,
                                      ImGuiSelectableFlags_AllowDoubleClick,
                                      ImVec2(0.0f, side))) {
                    labeled_selected_ = label;
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        actions.push_back(
                            [this, label] { session_.reveal_label(label); });
                    }
                }
                ImGui::SetItemTooltip("%s", row.tooltip.c_str());
                if (ImGui::BeginPopupContextItem("##label_row_menu")) {
                    labeled_selected_ = label;
                    if (ImGui::MenuItem("Zoom to Label")) {
                        actions.push_back(
                            [this, label] { session_.reveal_label(label); });
                    }
                    if (ImGui::MenuItem("Zoom to Layer")) {
                        actions.push_back([this, id] {
                            session_.zoom_to_layer_asked(id, true);
                        });
                    }
                    ImGui::EndPopup();
                }
                ImGui::Unindent(side);
            }
            ImGui::PopID();
        }
    }
    clipper.End();
    ImGui::PopStyleVar();
    if (labeled_rows_.empty()) {
        ImGui::TextDisabled("No labels yet");
    }
    ImGui::EndChild();
    ImGui::End();
    for (const Then& action : actions) action();
}

// -- Waypoints ------------------------------------------------------------------------

void Ui::waypoints_panel() {
    if (!ImGui::Begin("Waypoints")) {
        ImGui::End();
        return;
    }
    bool shown = session_.waypoints_shown();
    if (ImGui::Checkbox("Show on map", &shown)) {
        session_.set_waypoints_shown(shown);
    }
    ImGui::SetItemTooltip("Show or hide every waypoint marker.");

    std::vector<Then> actions;
    const float buttons = ImGui::GetFrameHeightWithSpacing();
    if (ImGui::BeginTable("##waypoints", 2,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                              ImGuiTableFlags_Resizable |
                              ImGuiTableFlags_BordersInnerV,
                          ImVec2(0.0f, -buttons))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Name");
        ImGui::TableSetupColumn("Coordinates");
        ImGui::TableHeadersRow();
        for (const Waypoint& waypoint : session_.project().waypoints) {
            const std::int64_t id = waypoint.id;
            ImGui::PushID(static_cast<int>(id));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(waypoint.name.c_str(),
                                  waypoint_selected_ == id,
                                  ImGuiSelectableFlags_SpanAllColumns |
                                      ImGuiSelectableFlags_AllowDoubleClick)) {
                waypoint_selected_ = id;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    actions.push_back([this, id] { session_.go_to_waypoint(id); });
                }
            }
            if (ImGui::BeginPopupContextItem("##waypoint_row_menu")) {
                waypoint_selected_ = id;
                if (ImGui::MenuItem("Go to Waypoint")) {
                    actions.push_back([this, id] { session_.go_to_waypoint(id); });
                }
                if (ImGui::MenuItem("Rename Waypoint...")) {
                    const std::string name = waypoint.name;
                    actions.push_back([this, id, name] {
                        prompt("Rename Waypoint", "Name:", name, false,
                               [this, id](const std::string& text) {
                                   session_.rename_waypoint(id, text);
                               });
                    });
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Remove Waypoint")) {
                    actions.push_back([this, id] { session_.remove_waypoint(id); });
                }
                ImGui::EndPopup();
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(
                format_lat_lon(LatLon{waypoint.lat, waypoint.lon}).c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (ImGui::Button("Add by coordinates...")) go_to_coordinates(true);
    ImGui::SetItemTooltip(
        "Add a waypoint at a typed latitude/longitude. Right-click the map "
        "to add one where you click.");
    ImGui::SameLine();
    ImGui::BeginDisabled(session_.project().waypoint(waypoint_selected_) ==
                         nullptr);
    if (ImGui::Button("Remove")) {
        const std::int64_t id = waypoint_selected_;
        actions.push_back([this, id] { session_.remove_waypoint(id); });
    }
    ImGui::SetItemTooltip("Remove the selected waypoint.");
    ImGui::EndDisabled();
    ImGui::End();
    for (const Then& action : actions) action();
}

// -- Hard Negatives -------------------------------------------------------------------

void Ui::hard_negatives_panel() {
    if (!ImGui::Begin("Hard Negatives")) {
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("Images flagged as hard negative sources");
    ImGui::SetItemTooltip(
        "Right-click the map over an image > Hard negative source flags "
        "it: an image known to hold none of the classes, for the HDF5 "
        "export to cut negative examples from.");
    std::vector<Then> actions;
    if (ImGui::BeginTable("##hard_negatives", 2,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                              ImGuiTableFlags_Resizable |
                              ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Name");
        ImGui::TableSetupColumn("Group");
        ImGui::TableHeadersRow();
        int row = 0;
        for (const auto& image : session_.project().images()) {
            if (!image->hard_negative_source) continue;
            const LayerId id = session_.scene().id_of(image->path);
            ImGui::PushID(row++);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(image->name.c_str(), false,
                                  ImGuiSelectableFlags_SpanAllColumns |
                                      ImGuiSelectableFlags_AllowDoubleClick) &&
                ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                actions.push_back([this, id] {
                    session_.zoom_to_layer_asked(id, true);
                });
            }
            ImGui::SetItemTooltip("%s", image->path.c_str());
            if (ImGui::BeginPopupContextItem("##hard_negative_menu")) {
                if (ImGui::MenuItem("Zoom to Layer")) {
                    actions.push_back([this, id] {
                        session_.zoom_to_layer_asked(id, true);
                    });
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Remove hard negative flag")) {
                    actions.push_back(
                        [this, id] { session_.toggle_hard_negative(id); });
                }
                ImGui::EndPopup();
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(image->group.c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::End();
    for (const Then& action : actions) action();
}

}  // namespace geolabeller::app
