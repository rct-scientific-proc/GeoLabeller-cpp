#include "view/tree.h"

#include <algorithm>

namespace geolabeller::view {

namespace {

std::vector<std::string> split(std::string_view path) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= path.size()) {
        const size_t slash = path.find('/', start);
        const size_t end = slash == std::string_view::npos ? path.size() : slash;
        if (end > start) parts.emplace_back(path.substr(start, end - start));
        if (slash == std::string_view::npos) break;
        start = slash + 1;
    }
    return parts;
}

TreeNode* child_group(TreeNode* parent, std::string_view name) {
    for (const auto& child : parent->children) {
        if (child->is_group && !child->nongeo_root && child->name == name) {
            return child.get();
        }
    }
    return nullptr;
}

void selected_under(TreeNode* node, std::vector<TreeNode*>& out) {
    for (const auto& child : node->children) {
        if (child->selected) out.push_back(child.get());
        if (child->is_group) selected_under(child.get(), out);
    }
}

void unselect_under(TreeNode* node) {
    for (const auto& child : node->children) {
        child->selected = false;
        if (child->is_group) unselect_under(child.get());
    }
}

}  // namespace

Tree::Tree() : root_(std::make_unique<TreeNode>()) {
    root_->is_group = true;
    root_->expanded = true;
}

void Tree::clear() {
    root_->children.clear();
    by_layer_.clear();
    anchor_ = nullptr;
    changed();
}

TreeNode* Tree::add_group(std::string_view name, TreeNode* parent) {
    if (parent == nullptr) parent = root_.get();
    if (TreeNode* existing = child_group(parent, name)) return existing;
    auto group = std::make_unique<TreeNode>();
    group->is_group = true;
    group->name = std::string(name);
    group->parent = parent;
    TreeNode* made = group.get();
    parent->children.push_back(std::move(group));
    changed();
    return made;
}

TreeNode* Tree::ensure_group(std::string_view group_path, bool nongeo) {
    TreeNode* node = root_.get();
    if (nongeo) {
        TreeNode* plain = nullptr;
        for (const auto& child : root_->children) {
            if (child->nongeo_root) plain = child.get();
        }
        if (plain == nullptr) {
            auto group = std::make_unique<TreeNode>();
            group->is_group = true;
            group->nongeo_root = true;
            group->name = kNonGeoRoot;
            group->parent = root_.get();
            group->expanded = true;
            plain = group.get();
            root_->children.push_back(std::move(group));
            changed();
        }
        node = plain;
    }
    for (const std::string& part : split(group_path)) {
        node = add_group(part, node);
    }
    return node;
}

TreeNode* Tree::add_layer(LayerId id, std::string_view name,
                          std::string_view group_path, bool nongeo) {
    if (TreeNode* existing = node_of(id)) return existing;
    TreeNode* parent = ensure_group(group_path, nongeo);
    auto row = std::make_unique<TreeNode>();
    row->name = std::string(name);
    row->layer = id;
    row->parent = parent;
    TreeNode* made = row.get();
    parent->children.push_back(std::move(row));
    by_layer_[id] = made;
    changed();
    return made;
}

void Tree::forget(TreeNode* node, std::vector<LayerId>& gone) {
    if (node == anchor_) anchor_ = nullptr;
    if (!node->is_group) {
        by_layer_.erase(node->layer);
        gone.push_back(node->layer);
        return;
    }
    for (const auto& child : node->children) forget(child.get(), gone);
}

std::vector<LayerId> Tree::remove(TreeNode* node) {
    std::vector<LayerId> gone;
    if (node == nullptr || node == root_.get() || node->parent == nullptr) {
        return gone;
    }
    forget(node, gone);
    auto& siblings = node->parent->children;
    siblings.erase(std::remove_if(siblings.begin(), siblings.end(),
                                  [&](const std::unique_ptr<TreeNode>& child) {
                                      return child.get() == node;
                                  }),
                   siblings.end());
    changed();
    return gone;
}

void Tree::drop_empty_groups() {
    const auto sweep = [&](auto&& self, TreeNode* node) -> bool {
        // True when the node holds an image somewhere below.
        if (!node->is_group) return true;
        bool any = false;
        auto& children = node->children;
        for (auto it = children.begin(); it != children.end();) {
            if (self(self, it->get())) {
                any = true;
                ++it;
            } else {
                if (it->get() == anchor_) anchor_ = nullptr;
                it = children.erase(it);
            }
        }
        return any;
    };
    sweep(sweep, root_.get());
    changed();
}

TreeNode* Tree::node_of(LayerId id) const {
    const auto found = by_layer_.find(id);
    return found == by_layer_.end() ? nullptr : found->second;
}

bool Tree::holds(const TreeNode* node) const {
    const auto search = [&](auto&& self, const TreeNode* at) -> bool {
        if (at == node) return true;
        for (const auto& child : at->children) {
            if (self(self, child.get())) return true;
        }
        return false;
    };
    return node != nullptr && search(search, root_.get());
}

bool Tree::under_nongeo(const TreeNode* node) const {
    for (; node != nullptr; node = node->parent) {
        if (node->nongeo_root) return true;
    }
    return false;
}

std::string Tree::project_group(const TreeNode* group) const {
    std::vector<const TreeNode*> chain;
    for (const TreeNode* node = group;
         node != nullptr && node != root_.get() && !node->nongeo_root;
         node = node->parent) {
        chain.push_back(node);
    }
    std::string path;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        if (!path.empty()) path += '/';
        path += (*it)->name;
    }
    return path;
}

void Tree::layers_under(const TreeNode* node, std::vector<LayerId>& out) {
    if (node == nullptr) return;
    if (!node->is_group) {
        out.push_back(node->layer);
        return;
    }
    for (const auto& child : node->children) layers_under(child.get(), out);
}

std::vector<LayerId> Tree::layers_under(const TreeNode* node) const {
    std::vector<LayerId> layers;
    layers_under(node, layers);
    return layers;
}

std::vector<LayerId> Tree::layer_order() const {
    return layers_under(root_.get());
}

bool Tree::move(TreeNode* node, TreeNode* new_parent,
                std::optional<size_t> position) {
    if (new_parent == nullptr) new_parent = root_.get();
    if (node == nullptr || node == root_.get() || node->nongeo_root ||
        !new_parent->is_group) {
        return false;
    }
    for (const TreeNode* at = new_parent; at != nullptr; at = at->parent) {
        if (at == node) return false;       // into itself
    }
    TreeNode* old_parent = node->parent;
    auto& from = old_parent->children;
    const auto found =
        std::find_if(from.begin(), from.end(),
                     [&](const std::unique_ptr<TreeNode>& child) {
                         return child.get() == node;
                     });
    if (found == from.end()) return false;
    size_t old_index = static_cast<size_t>(found - from.begin());
    std::unique_ptr<TreeNode> held = std::move(*found);
    from.erase(found);
    auto& to = new_parent->children;
    size_t at = position ? std::min(*position, to.size() + 1) : to.size();
    if (position && old_parent == new_parent && old_index < at) --at;
    at = std::min(at, to.size());
    held->parent = new_parent;
    to.insert(to.begin() + static_cast<std::ptrdiff_t>(at), std::move(held));
    changed();
    return true;
}

void Tree::clear_selection() { unselect_under(root_.get()); }

void Tree::select_only(TreeNode* node) {
    clear_selection();
    if (node != nullptr && node != root_.get()) node->selected = true;
    anchor_ = node;
}

void Tree::toggle_selected(TreeNode* node) {
    if (node == nullptr || node == root_.get()) return;
    node->selected = !node->selected;
    anchor_ = node;
}

void Tree::select_range(TreeNode* node) {
    if (node == nullptr) return;
    if (anchor_ == nullptr) {
        select_only(node);
        return;
    }
    const std::vector<Row>& shown = rows();
    std::optional<size_t> a, b;
    for (size_t i = 0; i < shown.size(); ++i) {
        if (shown[i].node == anchor_) a = i;
        if (shown[i].node == node) b = i;
    }
    if (!a || !b) {
        select_only(node);
        return;
    }
    TreeNode* anchor = anchor_;
    clear_selection();
    for (size_t i = std::min(*a, *b); i <= std::max(*a, *b); ++i) {
        shown[i].node->selected = true;
    }
    anchor_ = anchor;
}

std::vector<TreeNode*> Tree::selection() const {
    std::vector<TreeNode*> selected;
    selected_under(root_.get(), selected);
    return selected;
}

TreeNode* Tree::first_selected() const {
    const std::vector<TreeNode*> selected = selection();
    return selected.empty() ? nullptr : selected.front();
}

TreeNode* Tree::selected_group() const {
    TreeNode* node = first_selected();
    if (node == nullptr) return nullptr;
    if (!node->is_group) node = node->parent;
    return node == root_.get() ? nullptr : node;
}

std::vector<LayerId> Tree::layers_in_selected_group() const {
    return layers_under(selected_group());
}

std::string Tree::selected_group_name() const {
    const TreeNode* group = selected_group();
    return group != nullptr ? group->name : std::string();
}

std::string Tree::selected_project_group() const {
    return project_group(selected_group());
}

std::optional<bool> Tree::selected_group_is_bottom_level() const {
    const TreeNode* group = selected_group();
    if (group == nullptr) return std::nullopt;
    for (const auto& child : group->children) {
        if (child->is_group) return false;
    }
    return true;
}

std::vector<Tree::GroupRow> Tree::group_rows() const {
    std::vector<GroupRow> rows;
    // A group's row before its groups' rows; its layers known after them.
    const auto walk = [&](auto&& self, const TreeNode* node, const std::string& above,
                          int depth) -> int {
        int layers = 0;
        for (const auto& child : node->children) {
            if (!child->is_group) {
                ++layers;
                continue;
            }
            const std::string path = above.empty() ? child->name : above + "/" + child->name;
            const size_t at = rows.size();
            rows.push_back({path, child->name, depth, 0});
            const int under = self(self, child.get(), path, depth + 1);
            rows[at].layers = under;
            layers += under;
        }
        return layers;
    };
    walk(walk, root_.get(), std::string(), 0);
    return rows;
}

std::string Tree::tree_path(const TreeNode* group) const {
    if (group == nullptr || !group->is_group) return {};
    std::vector<const TreeNode*> chain;
    for (const TreeNode* node = group; node != nullptr && node != root_.get();
         node = node->parent) {
        chain.push_back(node);
    }
    std::string path;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        if (!path.empty()) path += '/';
        path += (*it)->name;
    }
    return path;
}

TreeNode* Tree::group_at(std::string_view tree_path) const {
    if (tree_path.empty()) return nullptr;
    const auto find = [&](auto&& self, const TreeNode* node,
                          const std::string& above) -> TreeNode* {
        for (const auto& child : node->children) {
            if (!child->is_group) continue;
            const std::string here = above.empty() ? child->name : above + "/" + child->name;
            if (here == tree_path) return child.get();
            if (tree_path.size() > here.size() && tree_path[here.size()] == '/' &&
                tree_path.substr(0, here.size()) == here) {
                if (TreeNode* found = self(self, child.get(), here)) return found;
            }
        }
        return nullptr;
    };
    return find(find, root_.get(), std::string());
}

void Tree::walk_rows(TreeNode* node, int depth) {
    for (const auto& child : node->children) {
        rows_.push_back({child.get(), depth});
        if (child->is_group && child->expanded) {
            walk_rows(child.get(), depth + 1);
        }
    }
}

const std::vector<Tree::Row>& Tree::rows() {
    if (rows_stale_) {
        rows_.clear();
        walk_rows(root_.get(), 0);
        rows_stale_ = false;
    }
    return rows_;
}

void Tree::expand_all(TreeNode* node, bool expanded) {
    if (node == nullptr || !node->is_group) return;
    if (node != root_.get()) node->expanded = expanded;
    for (const auto& child : node->children) {
        expand_all(child.get(), expanded);
    }
    changed();
}

void Tree::reveal(TreeNode* node) {
    if (node == nullptr) return;
    for (TreeNode* at = node->parent; at != nullptr; at = at->parent) {
        if (!at->expanded) {
            at->expanded = true;
            rows_stale_ = true;
        }
    }
}

std::pair<int, int> Tree::count(TreeNode& node, const Scene& scene) {
    if (!node.is_group) {
        const Layer* layer = scene.get(node.layer);
        return {1, layer != nullptr && layer->visible ? 1 : 0};
    }
    int layers = 0;
    int shown = 0;
    for (const auto& child : node.children) {
        const auto [n, on] = count(*child, scene);
        layers += n;
        shown += on;
    }
    node.layer_count = layers;
    node.shown_count = shown;
    return {layers, shown};
}

void Tree::recount(const Scene& scene) {
    if (counted_scene_ == scene.version() && counted_tree_ == version_) return;
    count(*root_, scene);
    counted_scene_ = scene.version();
    counted_tree_ = version_;
}

CheckState Tree::check_state(const TreeNode& node, const Scene& scene) {
    if (!node.is_group) {
        const Layer* layer = scene.get(node.layer);
        return layer != nullptr && layer->visible ? CheckState::On
                                                  : CheckState::Off;
    }
    if (node.shown_count == 0) return CheckState::Off;
    return node.shown_count == node.layer_count ? CheckState::On
                                                : CheckState::Partly;
}

}  // namespace geolabeller::view
