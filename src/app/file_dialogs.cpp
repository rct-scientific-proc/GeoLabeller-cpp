#include "app/file_dialogs.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
// The window's own handle, for the dialog to stand above: Win32's on
// Windows, X11's elsewhere (nfd_glfw3.h reads whichever is exposed).
#ifdef _WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#else
#define GLFW_EXPOSE_NATIVE_X11
#endif
#include <GLFW/glfw3native.h>
#include <nfd.h>
#include <nfd_glfw3.h>

namespace geolabeller::app {

namespace {

std::vector<nfdu8filteritem_t> items_of(const std::vector<FileFilter>& filters) {
    std::vector<nfdu8filteritem_t> items;
    items.reserve(filters.size());
    for (const FileFilter& filter : filters) {
        items.push_back({filter.name, filter.extensions});
    }
    return items;
}

// The dialog belongs to the window: it stays above it and takes its input.
nfdwindowhandle_t parent_of(GLFWwindow* window) {
    nfdwindowhandle_t handle{};
    if (window != nullptr) NFD_GetNativeWindowFromGLFWWindow(window, &handle);
    return handle;
}

const nfdu8char_t* or_null(const std::string& text) {
    return text.empty() ? nullptr : text.c_str();
}

}  // namespace

std::optional<std::string> ask_open_file(GLFWwindow* window,
                                         const std::vector<FileFilter>& filters,
                                         const std::string& start_dir) {
    const auto items = items_of(filters);
    nfdopendialogu8args_t args{};
    args.filterList = items.data();
    args.filterCount = static_cast<nfdfiltersize_t>(items.size());
    args.defaultPath = or_null(start_dir);
    args.parentWindow = parent_of(window);
    nfdu8char_t* chosen = nullptr;
    if (NFD_OpenDialogU8_With(&chosen, &args) != NFD_OKAY) return std::nullopt;
    std::string path = chosen;
    NFD_FreePathU8(chosen);
    return path;
}

std::vector<std::string> ask_open_files(GLFWwindow* window,
                                        const std::vector<FileFilter>& filters,
                                        const std::string& start_dir) {
    const auto items = items_of(filters);
    nfdopendialogu8args_t args{};
    args.filterList = items.data();
    args.filterCount = static_cast<nfdfiltersize_t>(items.size());
    args.defaultPath = or_null(start_dir);
    args.parentWindow = parent_of(window);
    const nfdpathset_t* chosen = nullptr;
    std::vector<std::string> paths;
    if (NFD_OpenDialogMultipleU8_With(&chosen, &args) != NFD_OKAY) return paths;
    nfdpathsetsize_t count = 0;
    NFD_PathSet_GetCount(chosen, &count);
    for (nfdpathsetsize_t i = 0; i < count; ++i) {
        nfdu8char_t* path = nullptr;
        if (NFD_PathSet_GetPathU8(chosen, i, &path) == NFD_OKAY) {
            paths.emplace_back(path);
            NFD_PathSet_FreePathU8(path);
        }
    }
    NFD_PathSet_Free(chosen);
    return paths;
}

std::optional<std::string> ask_save_file(GLFWwindow* window,
                                         const std::vector<FileFilter>& filters,
                                         const std::string& start_dir,
                                         const std::string& default_name) {
    const auto items = items_of(filters);
    nfdsavedialogu8args_t args{};
    args.filterList = items.data();
    args.filterCount = static_cast<nfdfiltersize_t>(items.size());
    args.defaultPath = or_null(start_dir);
    args.defaultName = or_null(default_name);
    args.parentWindow = parent_of(window);
    nfdu8char_t* chosen = nullptr;
    if (NFD_SaveDialogU8_With(&chosen, &args) != NFD_OKAY) return std::nullopt;
    std::string path = chosen;
    NFD_FreePathU8(chosen);
    return path;
}

std::optional<std::string> ask_folder(GLFWwindow* window,
                                      const std::string& start_dir) {
    nfdpickfolderu8args_t args{};
    args.defaultPath = or_null(start_dir);
    args.parentWindow = parent_of(window);
    nfdu8char_t* chosen = nullptr;
    if (NFD_PickFolderU8_With(&chosen, &args) != NFD_OKAY) return std::nullopt;
    std::string path = chosen;
    NFD_FreePathU8(chosen);
    return path;
}

}  // namespace geolabeller::app
