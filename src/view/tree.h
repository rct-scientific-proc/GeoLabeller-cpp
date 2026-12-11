#pragma once

// The layer tree: groups of groups of images, as the Layers panel shows
// them. Which images are shown is the scene's to know; the tree knows how
// they are filed, what is selected and what is folded.
//
// An image's group in the project is its path here ("survey/pass 1").
// Plain pictures are filed under one root of their own, which is not part
// of that path.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "view/scene.h"

namespace geolabeller::view {

inline constexpr const char* kNonGeoRoot = "Non-Georeferenced";

struct TreeNode {
    bool is_group = false;
    std::string name;
    LayerId layer = kNoLayer;
    TreeNode* parent = nullptr;
    std::vector<std::unique_ptr<TreeNode>> children;
    bool expanded = false;
    bool selected = false;
    bool nongeo_root = false;   // the root the plain pictures are under

    // Layers below a group, and how many of them are shown (kept by
    // Tree::recount).
    int layer_count = 0;
    int shown_count = 0;
};

enum class CheckState { Off, Partly, On };

class Tree {
public:
    Tree();

    TreeNode& root() { return *root_; }
    const TreeNode& root() const { return *root_; }
    bool empty() const { return root_->children.empty(); }

    // The group at a project path ("a/b"), made with its parents if need
    // be; ``nongeo`` files it under the plain pictures' root. The root for
    // an empty path.
    TreeNode* ensure_group(std::string_view group_path, bool nongeo = false);
    // A new group under ``parent`` (the root when null). An existing
    // group of that name there is returned instead.
    TreeNode* add_group(std::string_view name, TreeNode* parent = nullptr);
    // A row for a layer, at the end of its group.
    TreeNode* add_layer(LayerId id, std::string_view name,
                        std::string_view group_path, bool nongeo = false);
    // Take a node and everything under it out. The layers that went.
    std::vector<LayerId> remove(TreeNode* node);
    void clear();
    // Groups left without a single image under them go, bottom up.
    void drop_empty_groups();

    TreeNode* node_of(LayerId id) const;
    bool holds(const TreeNode* node) const;

    // -- how images are filed ---------------------------------------------------
    // The project group of a group node: "" for the root and the plain
    // pictures' root.
    std::string project_group(const TreeNode* group) const;
    // Under the plain pictures' root.
    bool under_nongeo(const TreeNode* node) const;
    // Every layer under a node, top to bottom.
    static void layers_under(const TreeNode* node, std::vector<LayerId>& out);
    std::vector<LayerId> layers_under(const TreeNode* node) const;
    std::vector<LayerId> layer_order() const;
    // Move a node to another group (the root when null), before the child
    // at ``position`` or at the end. False for a move into itself.
    bool move(TreeNode* node, TreeNode* new_parent,
              std::optional<size_t> position = std::nullopt);

    // -- the selection ----------------------------------------------------------
    void select_only(TreeNode* node);
    void toggle_selected(TreeNode* node);
    // Every row from the last one clicked to this one.
    void select_range(TreeNode* node);
    void clear_selection();
    std::vector<TreeNode*> selection() const;
    TreeNode* first_selected() const;
    // The group the selection stands for: the selected group, or the
    // group of the selected image. Null with nothing selected, or an
    // image filed under no group.
    TreeNode* selected_group() const;
    std::vector<LayerId> layers_in_selected_group() const;
    std::string selected_group_name() const;
    std::string selected_project_group() const;
    // Whether the selected group holds no groups; nullopt when the
    // selection stands for no group.
    std::optional<bool> selected_group_is_bottom_level() const;

    // -- every group, for a list to choose one from (Find Objects' Group
    //    drop-down, 2026-12-11) --------------------------------------------------
    struct GroupRow {
        std::string path;       // in the tree: "survey/pass 1"
        std::string name;
        int depth = 0;          // 0 at the top of the tree
        int layers = 0;         // under it, its groups' included
    };
    // Every group, top to bottom; the plain pictures' root is one of them.
    std::vector<GroupRow> group_rows() const;
    // A group's path in the tree, the plain pictures' root part of it; ""
    // for the root and for what is no group.
    std::string tree_path(const TreeNode* group) const;
    // The group at a tree path, null when there is none. A name may hold a
    // '/' of its own: paths are matched whole, not split.
    TreeNode* group_at(std::string_view tree_path) const;

    // -- for the panel ----------------------------------------------------------
    struct Row {
        TreeNode* node = nullptr;
        int depth = 0;
    };
    // The rows in sight: every node whose parents are all unfolded.
    const std::vector<Row>& rows();
    // Something was added, removed, moved, folded or unfolded.
    void changed() { rows_stale_ = true; ++version_; }
    void expand_all(TreeNode* node, bool expanded);
    // Unfold the groups above a node, so its row is in sight.
    void reveal(TreeNode* node);

    // Bring every group's counts up to date with what the scene shows.
    void recount(const Scene& scene);
    static CheckState check_state(const TreeNode& node, const Scene& scene);

    std::uint64_t version() const { return version_; }

private:
    void walk_rows(TreeNode* node, int depth);
    static std::pair<int, int> count(TreeNode& node, const Scene& scene);
    void forget(TreeNode* node, std::vector<LayerId>& gone);

    std::unique_ptr<TreeNode> root_;
    std::unordered_map<LayerId, TreeNode*> by_layer_;
    std::vector<Row> rows_;
    bool rows_stale_ = true;
    TreeNode* anchor_ = nullptr;        // where a shift-click starts from
    std::uint64_t version_ = 0;
    std::uint64_t counted_scene_ = ~std::uint64_t{0};
    std::uint64_t counted_tree_ = ~std::uint64_t{0};
};

}  // namespace geolabeller::view
