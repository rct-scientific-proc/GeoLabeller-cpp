#include "core/settings_import.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#endif

namespace geolabeller {

namespace {

#ifdef _WIN32

std::wstring widened(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                         static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        out.data(), size);
    return out;
}

std::string narrowed(const wchar_t* text, size_t length) {
    if (length == 0) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(length),
                                         nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(length), out.data(), size,
                        nullptr, nullptr);
    return out;
}

// A registry string's characters: ``bytes`` of UTF-16, which may or may
// not end in a null.
std::wstring_view characters(const std::vector<BYTE>& data, DWORD bytes) {
    return {reinterpret_cast<const wchar_t*>(data.data()), bytes / sizeof(wchar_t)};
}

void read_key(HKEY key, const std::string& prefix, std::vector<ForeignSetting>& out,
              int depth) {
    if (depth > 8) return;      // QSettings nests by '/', never this deep
    DWORD subkeys = 0, longest_subkey = 0, values = 0, longest_name = 0, largest = 0;
    if (RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, &subkeys, &longest_subkey,
                         nullptr, &values, &longest_name, &largest, nullptr,
                         nullptr) != ERROR_SUCCESS) {
        return;
    }
    std::vector<wchar_t> name(longest_name + 1);
    std::vector<BYTE> data(largest + sizeof(wchar_t));
    for (DWORD i = 0; i < values; ++i) {
        DWORD name_length = longest_name + 1;
        DWORD bytes = largest;
        DWORD type = 0;
        if (RegEnumValueW(key, i, name.data(), &name_length, nullptr, &type, data.data(),
                          &bytes) != ERROR_SUCCESS ||
            name_length == 0) {      // none, or the key's unnamed default
            continue;
        }
        ForeignSetting found;
        found.key = prefix + narrowed(name.data(), name_length);
        switch (type) {
            case REG_SZ:
            case REG_EXPAND_SZ: {
                std::wstring_view text = characters(data, bytes);
                while (!text.empty() && text.back() == L'\0') text.remove_suffix(1);
                found.kind = ForeignSetting::Kind::Text;
                found.text = narrowed(text.data(), text.size());
                break;
            }
            case REG_MULTI_SZ: {
                // Strings one after another, each ending in a null; an
                // empty one (two nulls together) ends the list.
                const std::wstring_view all = characters(data, bytes);
                found.kind = ForeignSetting::Kind::Strings;
                size_t at = 0;
                while (at < all.size()) {
                    size_t end = all.find(L'\0', at);
                    if (end == std::wstring_view::npos) end = all.size();
                    if (end == at) break;
                    found.strings.push_back(narrowed(all.data() + at, end - at));
                    at = end + 1;
                }
                break;
            }
            case REG_DWORD:
                if (bytes < sizeof(std::int32_t)) continue;
                {
                    std::int32_t value = 0;     // QSettings' int: signed
                    std::memcpy(&value, data.data(), sizeof value);
                    found.kind = ForeignSetting::Kind::Number;
                    found.number = static_cast<double>(value);
                }
                break;
            case REG_QWORD:
                if (bytes < sizeof(std::int64_t)) continue;
                {
                    std::int64_t value = 0;
                    std::memcpy(&value, data.data(), sizeof value);
                    found.kind = ForeignSetting::Kind::Number;
                    found.number = static_cast<double>(value);
                }
                break;
            default:
                found.kind = ForeignSetting::Kind::Bytes;
                break;
        }
        out.push_back(std::move(found));
    }
    std::vector<wchar_t> subkey(longest_subkey + 1);
    for (DWORD i = 0; i < subkeys; ++i) {
        DWORD length = longest_subkey + 1;
        if (RegEnumKeyExW(key, i, subkey.data(), &length, nullptr, nullptr, nullptr,
                          nullptr) != ERROR_SUCCESS) {
            continue;
        }
        HKEY child = nullptr;
        if (RegOpenKeyExW(key, subkey.data(), 0, KEY_READ, &child) != ERROR_SUCCESS) {
            continue;
        }
        read_key(child, prefix + narrowed(subkey.data(), length) + "/", out, depth + 1);
        RegCloseKey(child);
    }
}

#endif  // _WIN32

enum class Type { Flag, Number, Text, Strings };

struct Brought {
    const char* python;     // the Python app's key
    const char* cpp;        // the C++ app's
    Type type;              // as the C++ app reads it
};

// Every setting both apps have. A window ported later that keeps a setting
// adds it here, under the Python app's key, so a first start brings it.
constexpr Brought kBrought[] = {
    // Who is working, and where they were.
    {"identity/user", "user/name", Type::Text},
    {"recent/projects", "recent/projects", Type::Strings},
    {"recent/dir/project", "recent/project_dir", Type::Text},
    {"recent/dir/imagery", "recent/image_dir", Type::Text},
    {"recent/dir/export", "recent/export_dir", Type::Text},
    {"recent/dir/review", "recent/review_dir", Type::Text},
    // The map's switches.
    {"view/pixel_values", "view/pixel_values", Type::Flag},
    {"view/label_markers", "view/label_markers", Type::Text},
    {"view/hover_snippet_px", "view/hover_snippet_px", Type::Number},
    {"view/hover_snippet_north_up", "view/hover_snippet_north_up", Type::Flag},
    {"cycle/stop_at_objects", "cycle/stop_at_objects", Type::Flag},
    {"cycle/link_to_stop", "cycle/link_to_stop", Type::Flag},
    {"labels/warn_move_other_image", "labels/warn_move_other_image", Type::Flag},
    // Imports, and Clean Close Labels.
    {"import/duplicate_policy", "import/duplicate_policy", Type::Text},
    {"import/duplicate_px", "import/duplicate_px", Type::Number},
    {"clean/distance_px", "clean/distance_px", Type::Number},
    {"clean/chip_px", "clean/chip_px", Type::Number},
    {"clean/classes", "clean/classes", Type::Text},
    {"clean/include_linked", "clean/include_linked", Type::Flag},
    // The Snippet Editor.
    {"snippet_editor/view", "snippet_editor/view", Type::Number},
    {"snippet_editor/sections_off", "snippet_editor/sections_off", Type::Text},
    {"snippet_editor/tool", "snippet_editor/tool", Type::Text},
    {"snippet_editor/grid_mode", "snippet_editor/grid_mode", Type::Text},
    {"snippet_editor/size_linked", "snippet_editor/size_linked", Type::Flag},
    {"snippet_editor/class_change_linked", "snippet_editor/class_change_linked",
     Type::Flag},
    {"snippet_editor/one_per_object", "snippet_editor/one_per_object", Type::Flag},
    {"snippet_editor/context_on", "snippet_editor/context_on", Type::Flag},
    {"snippet_editor/context_factor", "snippet_editor/context_factor", Type::Number},
    {"snippet_editor/label_point", "snippet_editor/label_point", Type::Flag},
    {"snippet_editor/advance_after_rating", "snippet_editor/advance_after_rating",
     Type::Flag},
    {"snippet_editor/wand_tolerance", "snippet_editor/wand_tolerance", Type::Number},
    {"mask_editor/allow_overlap", "mask_editor/allow_overlap", Type::Flag},
    // Model Review, and Suggest Confidence Ratings.
    {"model_review/class_order", "model_review/class_order", Type::Text},
    {"model_review/chip_size", "model_review/chip_size", Type::Number},
    {"model_review/centre_mark", "model_review/centre_mark", Type::Flag},
    {"model_review/columns", "model_review/columns", Type::Number},
    {"model_review/per_page", "model_review/per_page", Type::Number},
    {"model_review/show_reviewed", "model_review/show_reviewed", Type::Flag},
    {"model_review/tolerance", "model_review/tolerance", Type::Number},
    {"model_review/show_labelled", "model_review/show_labelled", Type::Flag},
    {"model_review/labelled_px", "model_review/labelled_px", Type::Number},
    {"model_review/more", "model_review/more", Type::Flag},
    {"model_review/learn", "model_review/learn", Type::Flag},
    {"model_review/reference_columns", "model_review/reference_columns", Type::Number},
    {"model_review/min_score", "model_review/min_score", Type::Number},
    {"model_review/details", "model_review/details", Type::Flag},
    {"model_review/context", "model_review/context", Type::Number},
    // Export > HDF5 Dataset: the last export's options, a JSON text
    // (3.0.0).
    {"h5_export/last_options", "h5_export/last_options", Type::Text},
    {"model_review/labels_panel", "model_review/labels_panel", Type::Flag},
    {"model_review/accept", "model_review/accept", Type::Number},
    {"confidence_review/accept", "confidence_review/accept", Type::Number},
    // Labels > Find Objects...: its choices and each project's training
    // set file, JSON texts.
    {"detection/settings", "detection/settings", Type::Text},
    {"detection/training_sets", "detection/training_sets", Type::Text},
};

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// A QSettings text as itself: "@@x" is an escaped "@x"; any other "@..."
// is a value of another type written as text ("@Invalid()" for none,
// "@Variant(...)", "@ByteArray(...)"), which nothing here can use.
std::optional<std::string> plain_text(const std::string& text) {
    if (text.rfind("@@", 0) == 0) return text.substr(1);
    if (!text.empty() && text[0] == '@') return std::nullopt;
    return text;
}

// A number written as text (QSettings writes a float so): digits, a sign,
// a point, an exponent - not "inf", hex or spaces around it.
std::optional<double> number_of(const std::string& text) {
    if (text.empty() ||
        text.find_first_not_of("0123456789.eE+-") != std::string::npos) {
        return std::nullopt;
    }
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(value)) return std::nullopt;
    return value;
}

std::optional<Json> as_type(const ForeignSetting& found, Type type) {
    using Kind = ForeignSetting::Kind;
    switch (found.kind) {
        case Kind::Bytes:
            return std::nullopt;
        case Kind::Number:
            if (type == Type::Number) return Json(found.number);
            if (type == Type::Flag) return Json(found.number != 0.0);
            return std::nullopt;
        case Kind::Strings: {
            if (type != Type::Strings) return std::nullopt;
            Json out = Json::array();
            for (const std::string& item : found.strings) {
                if (const auto text = plain_text(item)) out.push_back(*text);
            }
            return out;
        }
        case Kind::Text:
            break;
    }
    if (found.text == "@Invalid()" && type == Type::Strings) {
        return Json::array();       // an empty list
    }
    const std::optional<std::string> text = plain_text(found.text);
    if (!text) return std::nullopt;
    switch (type) {
        case Type::Text:
            return Json(*text);
        case Type::Strings:
            // A list of one, written as text; none, when that is empty
            // (recent.projects() reads it so).
            if (text->empty()) return Json::array();
            return Json::array({*text});
        case Type::Flag: {
            const std::string word = lower(*text);
            if (word == "true") return Json(true);
            if (word == "false") return Json(false);
            return std::nullopt;
        }
        case Type::Number:
            if (const auto value = number_of(*text)) return Json(*value);
            return std::nullopt;
    }
    return std::nullopt;
}

}  // namespace

Json imported_settings(const std::vector<ForeignSetting>& found) {
    Json out = Json::object();
    for (const ForeignSetting& setting : found) {
        for (const Brought& brought : kBrought) {
            if (setting.key != brought.python) continue;
            if (const auto value = as_type(setting, brought.type)) out[brought.cpp] = *value;
            break;
        }
    }
    return out;
}

std::vector<std::string> importable_keys() {
    std::vector<std::string> keys;
    for (const Brought& brought : kBrought) keys.emplace_back(brought.cpp);
    return keys;
}

std::vector<ForeignSetting> read_registry_settings(const std::string& key) {
    std::vector<ForeignSetting> found;
#ifdef _WIN32
    HKEY opened = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, widened(key).c_str(), 0, KEY_READ, &opened) !=
        ERROR_SUCCESS) {
        return found;
    }
    read_key(opened, "", found, 0);
    RegCloseKey(opened);
#else
    (void)key;
#endif
    return found;
}

}  // namespace geolabeller
