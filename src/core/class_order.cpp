#include "core/class_order.h"

#include <algorithm>
#include <unordered_set>

#include "core/json.h"
#include "core/python_json.h"
#include "core/python_text.h"

namespace geolabeller {

std::vector<std::string> ordered_classes(const std::vector<std::string>& project_names,
                                         const std::vector<std::string>& saved) {
    const std::unordered_set<std::string> have(project_names.begin(),
                                               project_names.end());
    std::vector<std::string> result;
    const auto listed = [&](const std::string& name) {
        return std::find(result.begin(), result.end(), name) != result.end();
    };
    for (const std::string& name : saved) {
        if (have.contains(name) && !listed(name)) result.push_back(name);
    }
    // [name for name in project if name not in result]: the result as it
    // stood before these, so a name twice in the project comes twice.
    const std::vector<std::string> before = result;
    for (const std::string& name : project_names) {
        if (std::find(before.begin(), before.end(), name) == before.end()) {
            result.push_back(name);
        }
    }
    return result;
}

std::vector<std::string> load_class_order(const Settings& settings) {
    const std::string raw = settings.text(kClassOrderKey, "");
    if (raw.empty()) return {};
    Json names;
    try {
        names = python_json_load(raw);
    } catch (const PythonJsonError&) {
        return {};
    }
    std::vector<std::string> out;
    if (!names.is_array()) return out;
    for (const Json& name : names) out.push_back(python_str(name));
    return out;
}

void save_class_order(Settings& settings, const std::vector<std::string>& names) {
    settings.set_text(kClassOrderKey, dump_python(Json(names), std::nullopt, true));
}

std::vector<std::string> with_rename(const std::vector<std::string>& names,
                                     std::string_view old_name,
                                     std::string_view new_name) {
    std::vector<std::string> out;
    out.reserve(names.size());
    for (const std::string& name : names) {
        out.push_back(name == old_name ? std::string(new_name) : name);
    }
    return out;
}

}  // namespace geolabeller
