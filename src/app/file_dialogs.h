#pragma once

// The system's own file dialogs. Each runs a loop of its own until it is
// answered, so they are opened after a frame is on the screen, never in
// the middle of one.

#include <optional>
#include <string>
#include <vector>

struct GLFWwindow;

namespace geolabeller::app {

struct FileFilter {
    const char* name;           // "GeoTIFF"
    const char* extensions;     // "tif,tiff"
};

// Paths are UTF-8. ``start_dir`` empty: wherever the system last was.
std::optional<std::string> ask_open_file(GLFWwindow* window,
                                         const std::vector<FileFilter>& filters,
                                         const std::string& start_dir);
std::vector<std::string> ask_open_files(GLFWwindow* window,
                                        const std::vector<FileFilter>& filters,
                                        const std::string& start_dir);
std::optional<std::string> ask_save_file(GLFWwindow* window,
                                         const std::vector<FileFilter>& filters,
                                         const std::string& start_dir,
                                         const std::string& default_name);
std::optional<std::string> ask_folder(GLFWwindow* window,
                                      const std::string& start_dir);

}  // namespace geolabeller::app
