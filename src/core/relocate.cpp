#include "core/relocate.h"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "core/canonical_path.h"
#include "core/paths.h"
#include "core/platform.h"
#include "core/python_lower.h"
#include "core/reseat.h"

namespace geolabeller {

namespace {

// -- Python's ntpath and posixpath, as far as the matching needs them --------

// How many bytes the first character of ``text`` takes. Python indexes
// text by character; a drive is "one character, then a colon".
size_t first_character_size(std::string_view text) {
    if (text.empty()) return 0;
    const auto lead = static_cast<unsigned char>(text[0]);
    size_t size = 1;
    if (lead >= 0xF0) {
        size = 4;
    } else if (lead >= 0xE0) {
        size = 3;
    } else if (lead >= 0xC0) {
        size = 2;
    }
    return std::min(size, text.size());
}

struct Split {
    std::string drive;
    std::string root;
    std::string rest;
};

// ntpath.splitroot: the drive ("C:", "\\server\share"), the root (one
// separator, or none) and what follows. Either separator is read; the
// pieces are cut from the path as given.
Split windows_split(std::string_view p) {
    std::string normal(p);
    std::replace(normal.begin(), normal.end(), '/', '\\');
    const auto piece = [&](size_t from, size_t count = std::string::npos) {
        return std::string(p.substr(std::min(from, p.size()), count));
    };
    if (!normal.empty() && normal[0] == '\\') {
        if (normal.size() > 1 && normal[1] == '\\') {
            // \\server\share\..., \\?\UNC\server\share\..., \\.\device\...
            std::string head = normal.substr(0, 8);
            for (char& c : head) {
                if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
            }
            const size_t start = head == "\\\\?\\UNC\\" ? 8 : 2;
            const size_t index = normal.find('\\', start);
            if (index == std::string::npos) return {std::string(p), "", ""};
            const size_t index2 = normal.find('\\', index + 1);
            if (index2 == std::string::npos) return {std::string(p), "", ""};
            return {piece(0, index2), piece(index2, 1), piece(index2 + 1)};
        }
        return {"", piece(0, 1), piece(1)};         // \Windows
    }
    const size_t letter = first_character_size(normal);
    if (letter > 0 && normal.size() > letter && normal[letter] == ':') {
        if (normal.size() > letter + 1 && normal[letter + 1] == '\\') {
            return {piece(0, letter + 1), piece(letter + 1, 1),
                    piece(letter + 2)};
        }
        return {piece(0, letter + 1), "", piece(letter + 1)};   // X:relative
    }
    return {"", "", std::string(p)};
}

// posixpath.splitroot: "/" is the root, exactly two leading slashes are
// a root of their own ("//"), three or more are one.
Split posix_split(std::string_view p) {
    const auto slash = [&](size_t i) { return i < p.size() && p[i] == '/'; };
    if (!slash(0)) return {"", "", std::string(p)};
    if (!slash(1) || slash(2)) return {"", "/", std::string(p.substr(1))};
    return {"", "//", std::string(p.substr(2))};
}

std::vector<std::string> split_on(std::string_view text, char separator) {
    std::vector<std::string> pieces;
    size_t begin = 0;
    for (;;) {
        const size_t end = text.find(separator, begin);
        pieces.emplace_back(text.substr(
            begin, end == std::string_view::npos ? end : end - begin));
        if (end == std::string_view::npos) break;
        begin = end + 1;
    }
    return pieces;
}

// pathlib's parsing of one path by one system's rules.
ParsedPath parsed_as(std::string_view path, bool windows) {
    ParsedPath out;
    out.windows = windows;
    if (path.empty()) return out;
    const char separator = windows ? '\\' : '/';
    std::string text(path);
    Split split;
    if (windows) {
        std::replace(text.begin(), text.end(), '/', '\\');
        split = windows_split(text);
        // A share with nothing after it is still a place: \\server\share
        // has the root \\server\share\.
        if (split.root.empty() && split.drive.starts_with('\\') &&
            !split.drive.ends_with('\\')) {
            const std::vector<std::string> pieces = split_on(split.drive, '\\');
            const auto device = [](const std::string& piece) {
                return piece.empty() || piece == "?" || piece == "." ||
                       piece == "?.";
            };
            if ((pieces.size() == 4 && !device(pieces[2])) ||
                pieces.size() == 6) {
                split.root = "\\";
            }
        }
    } else {
        split = posix_split(text);
    }
    out.drive = std::move(split.drive);
    out.root = std::move(split.root);
    for (std::string& piece : split_on(split.rest, separator)) {
        if (!piece.empty() && piece != ".") {
            out.tail.push_back(std::move(piece));
        }
    }
    return out;
}

// ntpath.join: ``paths`` after ``path``, a later absolute path or another
// drive starting over.
std::string windows_join(std::string_view path,
                         const std::vector<std::string>& paths) {
    Split result = windows_split(path);
    for (const std::string& p : paths) {
        Split next = windows_split(p);
        if (!next.root.empty()) {
            if (!next.drive.empty() || result.drive.empty()) {
                result.drive = next.drive;
            }
            result.root = next.root;
            result.rest = next.rest;
            continue;
        }
        if (!next.drive.empty() && next.drive != result.drive) {
            if (python_lower(next.drive) != python_lower(result.drive)) {
                result = std::move(next);       // another drive
                continue;
            }
            result.drive = next.drive;          // the same, in another case
        }
        if (!result.rest.empty() && result.rest.back() != '\\' &&
            result.rest.back() != '/') {
            result.rest += '\\';
        }
        result.rest += next.rest;
    }
    // A share and a relative path need a separator between them.
    if (!result.rest.empty() && result.root.empty() && !result.drive.empty() &&
        std::string_view(":\\/").find(result.drive.back()) ==
            std::string_view::npos) {
        return result.drive + '\\' + result.rest;
    }
    return result.drive + result.root + result.rest;
}

// str(PureWindowsPath(*parts)): the parts joined and written the Windows
// way. Parts of a POSIX path come out with the root "\".
std::string windows_text(const std::vector<std::string>& parts) {
    if (parts.empty()) return ".";
    const std::string joined = windows_join(
        parts.front(),
        std::vector<std::string>(parts.begin() + 1, parts.end()));
    const ParsedPath parsed = parsed_as(joined, true);
    std::string text = parsed.drive + parsed.root;
    if (text.empty() && !parsed.tail.empty() &&
        !windows_split(parsed.tail.front()).drive.empty()) {
        text = ".\\";       // so the first component is not read as a drive
    }
    for (size_t i = 0; i < parsed.tail.size(); ++i) {
        if (i > 0) text += '\\';
        text += parsed.tail[i];
    }
    return text.empty() ? "." : text;
}

// ntpath.normpath.
std::string windows_normal(std::string_view path) {
    std::string normal = canonical_path(path);
    std::replace(normal.begin(), normal.end(), '/', '\\');
    return normal;
}

// posixpath.join: ``paths`` after ``path``, an absolute one starting over.
std::string posix_join(std::string_view path,
                       const std::vector<std::string>& paths) {
    std::string result(path);
    for (const std::string& p : paths) {
        if (p.starts_with('/')) {
            result = p;
        } else if (result.empty() || result.ends_with('/')) {
            result += p;
        } else {
            result += '/';
            result += p;
        }
    }
    return result;
}

// posixpath.normpath.
std::string posix_normal(std::string_view path) {
    if (path.empty()) return ".";
    const Split split = posix_split(path);
    std::vector<std::string> kept;
    for (std::string& piece : split_on(split.rest, '/')) {
        if (piece.empty() || piece == ".") continue;
        if (piece != ".." || (split.root.empty() && kept.empty()) ||
            (!kept.empty() && kept.back() == "..")) {
            kept.push_back(std::move(piece));
        } else if (!kept.empty()) {
            kept.pop_back();
        }
    }
    std::string normal = split.root;
    for (size_t i = 0; i < kept.size(); ++i) {
        if (i > 0) normal += '/';
        normal += kept[i];
    }
    return normal.empty() ? "." : normal;
}

// str(PurePosixPath(*parts)).
std::string posix_text(const std::vector<std::string>& parts) {
    if (parts.empty()) return ".";
    const std::string joined = posix_join(
        parts.front(),
        std::vector<std::string>(parts.begin() + 1, parts.end()));
    const ParsedPath parsed = parsed_as(joined, false);
    std::string text = parsed.root;
    for (size_t i = 0; i < parsed.tail.size(); ++i) {
        if (i > 0) text += '/';
        text += parsed.tail[i];
    }
    return text.empty() ? "." : text;
}

// -- os.path and PurePath: this system's own ---------------------------------
//
// The Python app asks os.path, which is ntpath on Windows and posixpath
// elsewhere. So does this.

#ifdef _WIN32
constexpr bool kWindowsPaths = true;
#else
constexpr bool kWindowsPaths = false;
#endif

// os.path.join.
std::string os_join(std::string_view path, const std::vector<std::string>& paths) {
    return kWindowsPaths ? windows_join(path, paths) : posix_join(path, paths);
}

std::string os_join(std::string_view path, const std::string& name) {
    return os_join(path, std::vector<std::string>{name});
}

// str(PurePath(*parts)).
std::string os_text(const std::vector<std::string>& parts) {
    return kWindowsPaths ? windows_text(parts) : posix_text(parts);
}

// os.path.abspath: against the current folder, ".." and doubled
// separators settled.
std::string absolute_path(const std::string& path) {
    if (!kWindowsPaths) {
        if (path.starts_with('/')) return posix_normal(path);
        try {
            std::error_code error;
            const std::filesystem::path here =
                std::filesystem::current_path(error);
            if (!error) return posix_normal(posix_join(to_utf8(here), {path}));
        } catch (const std::exception&) {
        }
        return posix_normal(path);
    }
    const std::string normal = windows_normal(path);
    try {
        std::error_code error;
        const std::filesystem::path full =
            std::filesystem::absolute(from_utf8(normal), error);
        if (!error && !full.empty()) return to_utf8(full);
    } catch (const std::exception&) {
    }
    return normal;
}

// -- the disk ----------------------------------------------------------------

enum class Wanted { File, Anything, Link };

// os.path.isfile, os.path.exists and os.path.islink: false for whatever
// cannot be asked about.
bool on_disk(const std::string& path, Wanted wanted) {
    if (path.empty() || path.find('\0') != std::string::npos) return false;
    try {
        std::error_code error;
        const std::filesystem::path file = from_utf8(path);
        switch (wanted) {
            case Wanted::File:
                return std::filesystem::is_regular_file(file, error);
            case Wanted::Link:
                return std::filesystem::is_symlink(file, error);
            case Wanted::Anything:
                break;
        }
        return std::filesystem::exists(file, error);
    } catch (const std::exception&) {
        return false;
    }
}

// The folders and the other entries of ``folder``, by name, in the order
// the system lists them. False when it cannot be listed.
bool list_folder(const std::string& folder, std::vector<std::string>& folders,
                 std::vector<std::string>& files) {
    if (folder.empty()) return false;
    try {
        std::error_code error;
        std::filesystem::directory_iterator entry(from_utf8(folder), error);
        const std::filesystem::directory_iterator end;
        if (error) return false;
        while (entry != end) {
            std::error_code unreadable;
            const bool is_folder =
                entry->is_directory(unreadable) && !unreadable;
            (is_folder ? folders : files)
                .push_back(to_utf8(entry->path().filename()));
            entry.increment(error);
            if (error) return false;
        }
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

std::vector<std::string> keys_of(const std::vector<std::string>& parts) {
    std::vector<std::string> keys;
    keys.reserve(parts.size());
    for (const std::string& part : parts) keys.push_back(part_key(part));
    return keys;
}

int tail_overlap_of(const std::vector<std::string>& a,
                    const std::vector<std::string>& b) {
    size_t shared = 0;
    while (shared < a.size() && shared < b.size() &&
           a[a.size() - 1 - shared] == b[b.size() - 1 - shared]) {
        ++shared;
    }
    return static_cast<int>(shared);
}

}  // namespace

// -- stored paths ------------------------------------------------------------

std::vector<std::string> ParsedPath::parts() const {
    std::vector<std::string> out;
    out.reserve(tail.size() + 1);
    if (!drive.empty() || !root.empty()) out.push_back(drive + root);
    out.insert(out.end(), tail.begin(), tail.end());
    return out;
}

std::string ParsedPath::name() const {
    return tail.empty() ? std::string() : tail.back();
}

ParsedPath parse_path(std::string_view path) {
    const auto letter = [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    };
    const bool windows =
        path.find('\\') != std::string_view::npos ||
        (path.size() >= 2 && letter(path[0]) && path[1] == ':');
    return parsed_as(path, windows);
}

ParsedPath parse_path_as(std::string_view path, bool windows) {
    return parsed_as(path, windows);
}

std::string part_key(std::string_view part) {
    if (part == "/" || part == "\\") return "/";
    return python_lower(part);
}

int tail_overlap(std::string_view a, std::string_view b) {
    return tail_overlap_of(keys_of(parse_path(a).parts()),
                           keys_of(parse_path(b).parts()));
}

// -- is this file the image? -------------------------------------------------

bool verify_candidate(const std::string& candidate, const ImageEntry& image,
                      const HeaderReader& read_header) {
    const int width = image.original_width;
    const int height = image.original_height;
    const CrsKey recorded = image.crs_key();
    if (width == 0 && height == 0 && recorded.empty()) {
        return true;        // nothing on record to check against
    }
    if (!read_header) return false;
    const std::optional<FileHeader> header = read_header(candidate);
    if (!header) return false;
    if (!recorded.empty() && header->crs != recorded) return false;
    if ((width != 0 && header->width != width) ||
        (height != 0 && header->height != height)) {
        // A cropped copy of the image is still the image.
        return is_cropped_version(image, *header);
    }
    return true;
}

CandidateVerifier header_verifier(HeaderReader read_header) {
    return [reader = std::move(read_header)](const std::string& candidate,
                                             const ImageEntry& image) {
        return verify_candidate(candidate, image, reader);
    };
}

// -- beside the project file -------------------------------------------------

std::optional<std::string> resolve_against_dir(const std::string& missing_path,
                                               const std::string& base_dir) {
    const std::vector<std::string> parts = parse_path(missing_path).parts();
    std::optional<std::string> best;
    for (size_t count = 1; count < parts.size(); ++count) {
        std::string candidate = os_join(
            base_dir,
            std::vector<std::string>(
                parts.end() - static_cast<std::ptrdiff_t>(count), parts.end()));
        if (on_disk(candidate, Wanted::File)) {
            best = std::move(candidate);    // go on: a longer tail is surer
        }
    }
    return best;
}

std::vector<std::string> missing_images(const Project& project,
                                        const RelocateProgress& progress,
                                        size_t report_every) {
    const size_t total = project.image_count();
    std::vector<std::string> missing;
    size_t done = 0;
    for (const auto& image : project.images()) {
        if (progress && report_every != 0 && done % report_every == 0) {
            progress(done, total);
        }
        if (!on_disk(image->path, Wanted::Anything)) {
            missing.push_back(image->path);
        }
        ++done;
    }
    return missing;
}

int silently_resolve(Project& project, const std::string& project_dir,
                     const CandidateVerifier& verify,
                     const RelocateProgress& progress, size_t sample_every,
                     const std::vector<std::string>* missing) {
    std::vector<std::string> swept;
    if (missing == nullptr) swept = missing_images(project);
    const std::vector<std::string>& paths =
        missing == nullptr ? swept : *missing;
    const size_t total = paths.size();
    int relocated = 0;
    std::optional<PrefixRule> rule;
    size_t since_sample = 0;
    for (size_t i = 0; i < total; ++i) {
        const std::string& old_path = paths[i];
        if (progress && i % 50 == 0) progress(i, total);
        const ImageEntry* image = project.image(old_path);
        if (image == nullptr) continue;
        bool via_rule = false;
        std::optional<std::string> candidate;
        if (rule) candidate = apply_prefix_rule(old_path, *rule);
        if (candidate) {
            via_rule = true;
            ++since_sample;
            if (relocated < 4 || since_sample >= sample_every) {
                since_sample = 0;
                if (!verify(*candidate, *image)) {
                    rule.reset();       // the rule failed: full checks again
                    candidate.reset();
                    via_rule = false;   // what the search finds makes a rule
                }
            }
        }
        if (!candidate) {
            std::optional<std::string> found =
                resolve_against_dir(old_path, project_dir);
            if (!found || found->empty() || !verify(*found, *image)) continue;
            candidate = std::move(found);
        }
        const std::string place = absolute_path(*candidate);
        if (project.relocate_image(old_path, place)) {
            ++relocated;
            if (!via_rule) rule = infer_prefix_rule(old_path, place);
        }
    }
    if (progress && total != 0) progress(total, total);
    return relocated;
}

// -- one file located by hand ------------------------------------------------

std::optional<PrefixRule> infer_prefix_rule(std::string_view old_path,
                                            std::string_view new_path) {
    const std::vector<std::string> old_parts = parse_path(old_path).parts();
    const std::vector<std::string> new_parts = parse_path(new_path).parts();
    const size_t shared = static_cast<size_t>(
        tail_overlap_of(keys_of(old_parts), keys_of(new_parts)));
    if (shared == 0) return std::nullopt;
    const auto prefix = [shared](const std::vector<std::string>& parts) {
        if (parts.size() <= shared) return std::string();
        return os_text(std::vector<std::string>(
            parts.begin(), parts.end() - static_cast<std::ptrdiff_t>(shared)));
    };
    return PrefixRule{prefix(old_parts), prefix(new_parts)};
}

std::optional<std::string> apply_prefix_rule(std::string_view missing_path,
                                             const PrefixRule& rule) {
    const std::vector<std::string> parts = parse_path(missing_path).parts();
    const std::vector<std::string> old_parts =
        parse_path(rule.old_prefix).parts();
    if (parts.size() < old_parts.size()) return std::nullopt;
    for (size_t i = 0; i < old_parts.size(); ++i) {
        if (part_key(parts[i]) != part_key(old_parts[i])) return std::nullopt;
    }
    std::string candidate = os_join(
        rule.new_prefix,
        std::vector<std::string>(
            parts.begin() + static_cast<std::ptrdiff_t>(old_parts.size()),
            parts.end()));
    if (!on_disk(candidate, Wanted::File)) return std::nullopt;
    return candidate;
}

// -- a folder searched by name -----------------------------------------------

BasenameIndex build_basename_index(
    const std::string& base_dir, const std::set<std::string>& wanted_names,
    const std::function<void(size_t files_seen, size_t matches)>& progress) {
    BasenameIndex index;
    size_t seen = 0;
    size_t matches = 0;
    // A folder's own files first, then its folders in the order listed,
    // each to its end before the next: os.walk's order, which is the
    // order of the paths under one name.
    std::vector<std::string> waiting{base_dir};
    while (!waiting.empty()) {
        const std::string folder = std::move(waiting.back());
        waiting.pop_back();
        std::vector<std::string> folders;
        std::vector<std::string> files;
        if (!list_folder(folder, folders, files)) continue;
        for (const std::string& name : files) {
            ++seen;
            const std::string key = python_lower(name);
            if (wanted_names.count(key) != 0) {
                index[key].push_back(os_join(folder, name));
                ++matches;
            }
        }
        if (progress) progress(seen, matches);
        for (auto name = folders.rbegin(); name != folders.rend(); ++name) {
            std::string inner = os_join(folder, *name);
            // A link to a folder is not followed; a junction is.
            if (!on_disk(inner, Wanted::Link)) {
                waiting.push_back(std::move(inner));
            }
        }
    }
    return index;
}

std::set<std::string> wanted_names(
    const std::vector<const ImageEntry*>& images) {
    std::set<std::string> names;
    for (const ImageEntry* image : images) {
        names.insert(python_lower(parse_path(image->path).name()));
    }
    return names;
}

const char* status_name(ResolutionStatus status) {
    switch (status) {
        case ResolutionStatus::Found:
            return "found";
        case ResolutionStatus::Ambiguous:
            return "ambiguous";
        case ResolutionStatus::Missing:
            break;
    }
    return "missing";
}

std::vector<Resolution> match_missing(
    const std::vector<const ImageEntry*>& images, const BasenameIndex& index,
    const CandidateVerifier& verify, const RelocateProgress& progress) {
    std::vector<Resolution> results;
    results.reserve(images.size());
    const size_t total = images.size();
    for (size_t done = 0; done < total; ++done) {
        if (progress && done % 25 == 0) progress(done, total);
        const ImageEntry& image = *images[done];
        const std::string& old_path = image.path;
        const std::vector<std::string> old_keys =
            keys_of(parse_path(old_path).parts());
        const auto overlap = [&](const std::string& candidate) {
            return tail_overlap_of(keys_of(parse_path(candidate).parts()),
                                   old_keys);
        };

        static const std::vector<std::string> none;
        const auto listed =
            index.find(python_lower(parse_path(old_path).name()));
        const std::vector<std::string>& candidates =
            listed == index.end() ? none : listed->second;
        std::vector<std::string> survivors;
        for (const std::string& candidate : candidates) {
            if (verify(candidate, image)) survivors.push_back(candidate);
        }

        Resolution resolution;
        resolution.old_path = old_path;
        if (survivors.empty()) {
            resolution.note =
                candidates.empty()
                    ? "no file of this name"
                    : std::to_string(candidates.size()) +
                          " name match(es), none verified";
        } else if (survivors.size() == 1) {
            resolution.status = ResolutionStatus::Found;
            resolution.new_path = survivors.front();
        } else {
            std::vector<std::pair<int, const std::string*>> scored;
            for (const std::string& survivor : survivors) {
                scored.emplace_back(overlap(survivor), &survivor);
            }
            std::stable_sort(scored.begin(), scored.end(),
                             [](const auto& a, const auto& b) {
                                 return a.first > b.first;
                             });
            if (scored[0].first > scored[1].first) {
                resolution.status = ResolutionStatus::Found;
                resolution.new_path = *scored[0].second;
                resolution.note = "chosen from " +
                                  std::to_string(survivors.size()) +
                                  " verified candidates";
            } else {
                resolution.status = ResolutionStatus::Ambiguous;
                resolution.note = std::to_string(survivors.size()) +
                                  " equally plausible candidates";
            }
        }
        results.push_back(std::move(resolution));
    }

    // Two missing images may have matched the SAME file - twins whose
    // only surviving candidate is one file cannot both be it. It goes to
    // the one whose old path agrees strictly best, or to neither: two
    // label sets on one image is the guess this refuses to make.
    std::map<std::string, std::vector<size_t>> claims;
    for (size_t i = 0; i < results.size(); ++i) {
        if (results[i].status == ResolutionStatus::Found) {
            claims[path_normcase(*results[i].new_path)].push_back(i);
        }
    }
    for (const auto& [file, claimants] : claims) {
        if (claimants.size() < 2) continue;
        std::vector<std::pair<int, size_t>> scored;
        for (const size_t i : claimants) {
            scored.emplace_back(
                tail_overlap(*results[i].new_path, results[i].old_path), i);
        }
        std::stable_sort(scored.begin(), scored.end(),
                         [](const auto& a, const auto& b) {
                             return a.first > b.first;
                         });
        const bool keep = scored[0].first > scored[1].first;
        for (size_t k = keep ? 1 : 0; k < scored.size(); ++k) {
            Resolution& loser = results[scored[k].second];
            loser.status = ResolutionStatus::Ambiguous;
            loser.new_path.reset();
            loser.note = std::to_string(claimants.size()) +
                         " missing images matched this same file";
        }
    }
    return results;
}

std::vector<Resolution> relocate_by_prefix(
    const std::vector<const ImageEntry*>& images, const std::string& old_path,
    const std::string& new_path, const CandidateVerifier& verify,
    size_t sample_every, const RelocateProgress& progress) {
    std::optional<PrefixRule> rule = infer_prefix_rule(old_path, new_path);
    std::vector<Resolution> results;
    results.reserve(images.size());
    size_t checked = 0;
    size_t since_sample = 0;
    const size_t total = images.size();
    const auto missing = [](const ImageEntry& image, const char* note) {
        return Resolution{image.path, ResolutionStatus::Missing, std::nullopt,
                          note};
    };
    for (size_t done = 0; done < total; ++done) {
        if (progress && done % 25 == 0) progress(done, total);
        const ImageEntry& image = *images[done];
        if (image.path == old_path) {
            // The located file itself is verified too: pointing at the
            // wrong file must not rehome its labels.
            if (verify(new_path, image)) {
                results.push_back(Resolution{
                    image.path, ResolutionStatus::Found, new_path, ""});
            } else {
                results.push_back(
                    missing(image, "the chosen file does not match this "
                                   "image's recorded size/CRS"));
            }
            continue;
        }
        std::optional<std::string> candidate;
        if (rule) candidate = apply_prefix_rule(image.path, *rule);
        if (!candidate || candidate->empty()) {
            results.push_back(missing(image, "not at the inferred location"));
            continue;
        }
        ++since_sample;
        if (checked < 4 || since_sample >= sample_every) {
            since_sample = 0;
            ++checked;
            if (!verify(*candidate, image)) {
                rule.reset();       // the rule failed; trust no more of it
                results.push_back(
                    missing(image, "the inferred location does not match "
                                   "this image's recorded size/CRS"));
                continue;
            }
        }
        // Not sampled: trusted because the file is there, which
        // apply_prefix_rule has seen.
        results.push_back(Resolution{image.path, ResolutionStatus::Found,
                                     std::move(*candidate), ""});
    }
    return results;
}

// -- what the Locate Missing Images window says ------------------------------

std::string locate_intro(size_t missing_count) {
    return std::to_string(missing_count) +
           " image(s) in this project were not found at their recorded "
           "paths. Search a folder for them by name, or locate one by hand "
           "and its new location will be applied to the rest. Matches are "
           "verified against each image's recorded size and CRS before "
           "being trusted.";
}

std::string searching_status(size_t files_seen, size_t matches) {
    return "Searching: " + std::to_string(files_seen) + " files seen, " +
           std::to_string(matches) + " name matches...";
}

std::string verifying_status(size_t done, size_t total) {
    return "Verifying: " + std::to_string(done) + " of " +
           std::to_string(total) + " images...";
}

std::string applying_status(size_t done, size_t total) {
    return "Applying: " + std::to_string(done) + " of " +
           std::to_string(total) + " images...";
}

std::string result_text(const Resolution& resolution) {
    if (resolution.status == ResolutionStatus::Found) {
        return resolution.new_path.value_or("");
    }
    std::string text = status_name(resolution.status);
    if (!resolution.note.empty()) text += " - " + resolution.note;
    return text;
}

std::string result_tooltip(const Resolution& resolution) {
    if (resolution.status != ResolutionStatus::Found) return {};
    std::string text = resolution.new_path.value_or("");
    if (!resolution.note.empty()) text += "\n(" + resolution.note + ")";
    return text;
}

std::string apply_caption(size_t found) {
    return "Apply (" + std::to_string(found) + " found)";
}

std::vector<Resolution> found_resolutions(
    const std::vector<Resolution>& results) {
    std::vector<Resolution> latest;
    std::unordered_map<std::string, size_t> place;
    for (const Resolution& result : results) {
        const auto [at, added] = place.try_emplace(result.old_path,
                                                   latest.size());
        if (added) {
            latest.push_back(result);
        } else {
            latest[at->second] = result;
        }
    }
    std::erase_if(latest, [](const Resolution& result) {
        return result.status != ResolutionStatus::Found;
    });
    return latest;
}

// -- what the Remove Missing Images window says ------------------------------

std::string remove_intro(size_t missing_count) {
    return std::to_string(missing_count) +
           " image(s) in this project were not found. The ticked ones are "
           "removed from the project together with their labels, which "
           "otherwise stay in every save and ground truth export. Edit > "
           "Undo brings them back.";
}

std::string remove_warning(size_t missing_count, size_t project_image_count) {
    if (missing_count != 0 && missing_count >= project_image_count) {
        return "EVERY image in this project is missing. If they are on a "
               "drive or network share that is not connected, cancel and "
               "connect it - or use Locate Missing Images.";
    }
    return "If these are on a drive or network share that is not connected "
           "right now, cancel and connect it instead.";
}

RemovalCounts removal_counts(const std::vector<const ImageEntry*>& images,
                             const std::vector<std::string>& chosen_paths) {
    const std::unordered_set<std::string> chosen(chosen_paths.begin(),
                                                 chosen_paths.end());
    RemovalCounts counts;
    for (const ImageEntry* image : images) {
        if (chosen.count(image->path) == 0) continue;
        ++counts.images;
        counts.labels += image->labels.size();
    }
    return counts;
}

std::string remove_caption(const RemovalCounts& counts) {
    if (counts.images == 0) return "Remove";
    return "Remove " + std::to_string(counts.images) + " Image(s) and " +
           std::to_string(counts.labels) + " Label(s)";
}

}  // namespace geolabeller
