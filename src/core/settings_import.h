#pragma once

// The Python app's settings, brought over the first time the C++ app
// starts with no settings of its own (decision 7: the C++ app takes the
// Python app's place, and the person's habits come with it - the projects
// opened lately, who they are, the folders of each dialog, the Snippet
// Editor's sections and tools, the switches).
//
// The Python app keeps them in QSettings("GeoLabeller", "GeoLabeller"):
// on Windows, the registry key HKCU\Software\GeoLabeller\GeoLabeller, a
// subkey per group ("recent", "snippet_editor") and a value per setting.
// read_registry_settings reads that key; imported_settings says what each
// value found becomes: the name the C++ app uses for it (mostly the same;
// "identity/user" is "user/name", "recent/dir/project" is
// "recent/project_dir"), as the type the C++ app reads it as. QSettings
// writes a bool as "true"/"false", a float as text, an int as a DWORD, a
// list of text as a multi-string, and anything else as "@Type(...)" or
// bytes; what is not one of those, does not read as the type wanted, or
// is not a setting the C++ app has (the windows' saved geometry, the
// removed Find Candidates), is left behind.

#include <string>
#include <vector>

#include "core/json.h"

namespace geolabeller {

// One value as the registry holds it. ``key`` is the QSettings key: the
// subkeys below the app's key and the value's name, with '/' between
// ("recent/dir/project").
struct ForeignSetting {
    enum class Kind { Text, Number, Strings, Bytes };
    std::string key;
    Kind kind = Kind::Text;
    std::string text;                   // Text
    double number = 0.0;                // Number (a DWORD or QWORD)
    std::vector<std::string> strings;   // Strings (a multi-string)
};

// The C++ settings for what was found: key -> value, typed as the C++ app
// reads it (bool, number, text, or a list of text).
Json imported_settings(const std::vector<ForeignSetting>& found);

// The settings brought over, by C++ key, for the tests and the notes.
std::vector<std::string> importable_keys();

// Where QSettings("GeoLabeller", "GeoLabeller") keeps the Python app's
// settings on Windows, below HKEY_CURRENT_USER.
inline constexpr const char* kPythonSettingsKey = "Software\\GeoLabeller\\GeoLabeller";

// Every value below HKEY_CURRENT_USER\<key>, its subkeys' included, as
// QSettings keys ('/' between the subkeys and the name). Nothing when the
// key is not there, or off Windows. Only reads.
std::vector<ForeignSetting> read_registry_settings(const std::string& key);

}  // namespace geolabeller
