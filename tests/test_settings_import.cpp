// The Python app's settings brought over on the C++ app's first start
// (core/settings_import, decision 7). The registry values are the ones
// QSettings wrote for the Python app's own setters
// (tests/oracle/make_settings_import_fixtures.py): each session puts them,
// byte for byte, under a throwaway key of this run's own, reads them back
// as the app reads the Python app's key, and compares what is found and
// what the import makes of it with what Python found and read back.

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#ifdef _WIN32
#include <windows.h>
#endif

#include "core/json.h"
#include "core/platform.h"
#include "core/settings.h"
#include "core/settings_import.h"
#include "scratch.h"

using namespace geolabeller;

namespace {

const std::string kTestRoot = "Software\\GeoLabellerCppTests";

Json sessions() {
    std::ifstream in(std::string(GEOLABELLER_FIXTURES) + "/settings_import/sessions.json",
                     std::ios::binary);
    REQUIRE(in);
    std::stringstream text;
    text << in.rdbuf();
    return Json::parse(text.str())["sessions"];
}

#ifdef _WIN32

std::wstring wide(const std::string& text) {
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                         static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(),
                        size);
    return out;
}

std::vector<BYTE> bytes_of(const std::string& hex) {
    std::vector<BYTE> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<BYTE>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    }
    return out;
}

// A key of this run's own, below kTestRoot in HKEY_CURRENT_USER, taken
// away when done - never the Python app's.
class ThrowawayKey {
public:
    explicit ThrowawayKey(int session)
        : path_(kTestRoot + "\\SettingsImport_" + std::to_string(process_id()) + "_" +
                std::to_string(session)) {
        remove();
    }
    ~ThrowawayKey() {
        remove();
        // The parent too, once nothing else is under it.
        RegDeleteKeyW(HKEY_CURRENT_USER, wide(kTestRoot).c_str());
    }
    ThrowawayKey(const ThrowawayKey&) = delete;
    ThrowawayKey& operator=(const ThrowawayKey&) = delete;

    const std::string& path() const { return path_; }

    // ``key`` as QSettings names it: subkeys and the value's name, '/'
    // between.
    void put(const std::string& key, DWORD type, const std::vector<BYTE>& data) const {
        std::string subkey = path_;
        std::string name = key;
        if (const size_t slash = key.rfind('/'); slash != std::string::npos) {
            std::string groups = key.substr(0, slash);
            std::replace(groups.begin(), groups.end(), '/', '\\');
            subkey += "\\" + groups;
            name = key.substr(slash + 1);
        }
        HKEY opened = nullptr;
        REQUIRE(RegCreateKeyExW(HKEY_CURRENT_USER, wide(subkey).c_str(), 0, nullptr, 0,
                                KEY_WRITE, nullptr, &opened, nullptr) == ERROR_SUCCESS);
        const LSTATUS set = RegSetValueExW(opened, wide(name).c_str(), 0, type,
                                           data.empty() ? nullptr : data.data(),
                                           static_cast<DWORD>(data.size()));
        RegCloseKey(opened);
        REQUIRE(set == ERROR_SUCCESS);
    }

private:
    void remove() const { RegDeleteTreeW(HKEY_CURRENT_USER, wide(path_).c_str()); }

    std::string path_;
};

Json found_json(const ForeignSetting& found) {
    Json out = {{"key", found.key}};
    switch (found.kind) {
        case ForeignSetting::Kind::Text:
            out["kind"] = "text";
            out["text"] = found.text;
            break;
        case ForeignSetting::Kind::Number:
            out["kind"] = "number";
            out["number"] = found.number;
            break;
        case ForeignSetting::Kind::Strings:
            out["kind"] = "strings";
            out["strings"] = found.strings;
            break;
        case ForeignSetting::Kind::Bytes:
            out["kind"] = "bytes";
            break;
    }
    return out;
}

#endif  // _WIN32

ForeignSetting foreign_of(const Json& found) {
    ForeignSetting out;
    out.key = found["key"].get<std::string>();
    const std::string kind = found["kind"].get<std::string>();
    if (kind == "text") {
        out.kind = ForeignSetting::Kind::Text;
        out.text = found["text"].get<std::string>();
    } else if (kind == "number") {
        out.kind = ForeignSetting::Kind::Number;
        out.number = found["number"].get<double>();
    } else if (kind == "strings") {
        out.kind = ForeignSetting::Kind::Strings;
        out.strings = found["strings"].get<std::vector<std::string>>();
    } else {
        out.kind = ForeignSetting::Kind::Bytes;
    }
    return out;
}

// For comparing: numbers as doubles, so 512 and 512.0 are one value, and
// keys in any order (nlohmann::json keeps them sorted; Json, as written).
nlohmann::json numbers_as_doubles(const Json& value) {
    if (value.is_number()) return nlohmann::json(value.get<double>());
    if (value.is_object()) {
        nlohmann::json out = nlohmann::json::object();
        for (const auto& [key, item] : value.items()) out[key] = numbers_as_doubles(item);
        return out;
    }
    if (value.is_array()) {
        nlohmann::json out = nlohmann::json::array();
        for (const Json& item : value) out.push_back(numbers_as_doubles(item));
        return out;
    }
    return nlohmann::json::parse(value.dump());
}

}  // namespace

#ifdef _WIN32

TEST_CASE("The registry is read as QSettings wrote it", "[settings_import]") {
    const Json all = sessions();
    REQUIRE(all.size() >= 20);
    int index = 0;
    for (const Json& session : all) {
        CAPTURE(index);
        const ThrowawayKey key(index++);
        for (const Json& value : session["values"]) {
            key.put(value["key"].get<std::string>(), value["type"].get<DWORD>(),
                    bytes_of(value["data"].get<std::string>()));
        }
        std::vector<ForeignSetting> found = read_registry_settings(key.path());
        std::sort(found.begin(), found.end(),
                  [](const ForeignSetting& a, const ForeignSetting& b) { return a.key < b.key; });
        const Json& wanted = session["found"];
        for (size_t i = 0; i < std::min(found.size(), wanted.size()); ++i) {
            const nlohmann::json read = numbers_as_doubles(found_json(found[i]));
            CAPTURE(read.dump(), wanted[i].dump());
            REQUIRE(read == numbers_as_doubles(wanted[i]));
        }
        REQUIRE(found.size() == wanted.size());
        // And what the app makes of it, read from the registry.
        REQUIRE(numbers_as_doubles(imported_settings(found)) ==
                numbers_as_doubles(session["expected"]));
    }
}

#endif  // _WIN32

TEST_CASE("What the Python app wrote becomes the C++ app's settings",
          "[settings_import]") {
    // From what Python found, without the registry: the conversion alone.
    std::set<std::string> brought;
    for (const Json& session : sessions()) {
        std::vector<ForeignSetting> found;
        for (const Json& one : session["found"]) found.push_back(foreign_of(one));
        const Json made = imported_settings(found);
        REQUIRE(numbers_as_doubles(made) == numbers_as_doubles(session["expected"]));
        for (const auto& [key, value] : made.items()) brought.insert(key);
    }
    // Every setting the import knows was brought in some session: the
    // C++ names are the ones the oracle expects, one for one.
    const std::vector<std::string> keys = importable_keys();
    REQUIRE(std::set<std::string>(keys.begin(), keys.end()).size() == keys.size());
    for (const std::string& key : keys) {
        CAPTURE(key);
        REQUIRE(brought.count(key) == 1);
    }
    REQUIRE(brought.size() == keys.size());
}

TEST_CASE("The settings brought over are read as the app reads them", "[settings_import]") {
    const std::filesystem::path folder = testing::scratch_root() / "settings_import";
    std::filesystem::remove_all(folder);
    const std::filesystem::path file = folder / "settings.json";
    std::vector<ForeignSetting> found(5);
    found[0].key = "identity/user";
    found[0].text = "Zo\xc3\xab";
    found[1].key = "snippet_editor/view";
    found[1].kind = ForeignSetting::Kind::Number;
    found[1].number = 1;
    found[2].key = "view/pixel_values";
    found[2].text = "true";
    found[3].key = "recent/projects";
    found[3].kind = ForeignSetting::Kind::Strings;
    found[3].strings = {"C:/a.geolabel", "@@b.geolabel"};
    found[4].key = "clean/distance_px";
    found[4].text = "12.5";
    {
        Settings settings(file);
        settings.set_text("view/label_markers", "dots");
        settings.set_text("user/name", "someone before");
        settings.merge(imported_settings(found));
        REQUIRE(settings.text("user/name") == "Zo\xc3\xab");
    }
    // Written, and read back typed: a value already there replaced, the
    // others kept beside them.
    const Settings back(file);
    REQUIRE(back.text("user/name") == "Zo\xc3\xab");
    REQUIRE(back.number("snippet_editor/view", 0.0) == 1.0);
    REQUIRE(back.flag("view/pixel_values", false));
    REQUIRE(recent_projects(back) ==
            std::vector<std::string>{"C:/a.geolabel", "@b.geolabel"});
    REQUIRE(back.number("clean/distance_px", 0.0) == 12.5);
    REQUIRE(back.text("view/label_markers") == "dots");
    REQUIRE_FALSE(back.has("identity/user"));
}

TEST_CASE("No Python settings is nothing brought", "[settings_import]") {
#ifdef _WIN32
    const ThrowawayKey key(-1);     // made by nobody: not there
    REQUIRE(read_registry_settings(key.path()).empty());
#else
    // No registry here: nothing is found, whatever is asked for.
    REQUIRE(read_registry_settings(kTestRoot).empty());
#endif
    REQUIRE(imported_settings({}).empty());
    Settings settings;
    settings.merge(Json::object());
    settings.merge(Json::array());
    REQUIRE_FALSE(settings.has("user/name"));
}
