#pragma once

// The order of the classes in the Model Review window: the user's, so a
// key number can be put on the class they want. The C++ counterpart of the
// Python app's app/model_review/class_order.py.
//
// The keys 1-9 and Shift+1-9 pick classes by their place in the window's
// list. A class dragged up or down the Labels panel changes the window's
// order, kept in the settings by name, so it holds across sessions and
// across projects that share class names. The project's own list is not
// touched: its order gives every class its colour, and the map and the
// other windows read it.

#include <string>
#include <string_view>
#include <vector>

#include "core/settings.h"

namespace geolabeller {

// Kept as the text of a JSON list, as the Python app keeps it.
inline constexpr const char* kClassOrderKey = "model_review/class_order";

// ordered: the saved names the project has, in the saved order, then the
// project's others in the project's order.
std::vector<std::string> ordered_classes(const std::vector<std::string>& project_names,
                                         const std::vector<std::string>& saved);

// load_order: the saved order, a list of names; nothing where there is
// none or the value is not what was written. An item that is not text is
// named as str() spells it, as in Python.
std::vector<std::string> load_class_order(const Settings& settings);

// save_order: json.dumps of the names.
void save_class_order(Settings& settings, const std::vector<std::string>& names);

// with_rename: the order with ``old_name`` called ``new_name``: a renamed
// class keeps its place under its key.
std::vector<std::string> with_rename(const std::vector<std::string>& names,
                                     std::string_view old_name,
                                     std::string_view new_name);

}  // namespace geolabeller
