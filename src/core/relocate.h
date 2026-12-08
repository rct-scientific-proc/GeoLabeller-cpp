#pragma once

// Finding a project's images again on a machine where the paths changed:
// the logic of the Python app's app/relocate.py.
//
// Projects are shared between machines that hold the same imagery under
// other paths - another user profile, another drive letter, a copied
// folder tree, the other operating system. The project file stores
// absolute paths, so on the second machine the images are "missing"
// though they are all there. Three ways back, cheapest first:
//
// - silently_resolve: each missing path is tried against the project
//   file's own folder, by longer and longer path tails. Imagery that
//   travelled with the project is found before anyone is asked.
// - infer_prefix_rule / apply_prefix_rule: the user locates ONE missing
//   file by hand; what differs between its old and new place becomes a
//   rule that moves every sibling without a search.
// - build_basename_index / match_missing: the user points at a folder; one
//   walk indexes it and each missing image is matched by file name.
//
// Matching is careful on purpose. A candidate that only shares a file
// name is checked against the size and CRS the project recorded; of
// several that pass, the one whose path agrees furthest with the old path
// wins, and a tie resolves nothing. A wrong match would put every label
// on the wrong image, which is far worse than asking the user to look.
//
// Paths are UTF-8. A stored path is read by the rules of the system that
// wrote it (parse_path); paths made here are Windows paths, as the Python
// app makes them on Windows.

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "core/file_header.h"
#include "core/project.h"

namespace geolabeller {

// -- stored paths ------------------------------------------------------------

// A path taken apart as Python's pathlib does it.
struct ParsedPath {
    // Read by Windows rules (PureWindowsPath) or POSIX ones.
    bool windows = false;
    std::string drive;      // "C:", "\\server\share", or none
    std::string root;       // "\", "/", "//", or none
    std::vector<std::string> tail;      // the components after those

    // pathlib's .parts: the drive and root as one first part when there
    // is either ("C:\", "/", "\\server\share\"), then the components.
    std::vector<std::string> parts() const;
    // The last component, the file's name; "" when there is none.
    std::string name() const;
};

// A path stored in a project, read by the rules of the system that wrote
// it: a backslash or a leading drive letter mean Windows, anything else
// POSIX. Reading every path by this machine's rules would make one giant
// component of the other system's, and nothing would match. Empty and "."
// components are dropped; ".." is kept. (The Python app's _parse.)
ParsedPath parse_path(std::string_view path);

// The path read by one system's rules whatever it holds: PureWindowsPath
// (``windows``) or PurePosixPath.
ParsedPath parse_path_as(std::string_view path, bool windows);

// One part of a parsed path, comparable across the two systems: lower
// case (python_lower), and either system's root as "/".
std::string part_key(std::string_view part);

// How many trailing parts two paths share, compared by part_key: 3 for
// "/home/alice/imagery/x/a.tif" against "C:\data\imagery\x\a.tif".
int tail_overlap(std::string_view a, std::string_view b);

// -- is this file the image? -------------------------------------------------

// Could the file ``candidate`` be the project's ``image``, and not just a
// file of the same name? Its size must be the recorded one - or it must be
// a cropped copy of the image (is_cropped_version; re-seating then puts
// the labels right) - and its CRS the recorded one, when the project
// recorded any. An image with no size and no CRS on record passes unread.
// False when ``read_header`` cannot read the file.
bool verify_candidate(const std::string& candidate, const ImageEntry& image,
                      const HeaderReader& read_header);

// The check the matching below runs on a candidate.
using CandidateVerifier =
    std::function<bool(const std::string& candidate, const ImageEntry& image)>;

// verify_candidate over ``read_header``, as a CandidateVerifier.
CandidateVerifier header_verifier(HeaderReader read_header);

// Called now and then by the long passes with (done, total).
using RelocateProgress = std::function<void(size_t done, size_t total)>;

// -- beside the project file -------------------------------------------------

// The file under ``base_dir`` that ends as ``missing_path`` does: the name
// alone, then its folder and the name, and so on; the longest tail that
// is a file wins. The path's first part is never tried. nullopt when no
// tail is there.
std::optional<std::string> resolve_against_dir(const std::string& missing_path,
                                               const std::string& base_dir);

// The image paths of ``project`` that do not exist, in project order.
// ``progress`` is called before the first look and every ``report_every``
// paths after.
std::vector<std::string> missing_images(const Project& project,
                                        const RelocateProgress& progress = {},
                                        size_t report_every = 200);

// Re-key the missing images found under ``project_dir``; how many moved.
// What is not found stays as it was, for the user to locate.
//
// A tree copied whole beside the project is one change of prefix, so
// after the first verified match its rule (infer_prefix_rule) is tried
// first: one look per image, verified on the first few and then one in
// ``sample_every``. A sampled failure drops the rule, and that image and
// those after go back to the fully verified tail search, which infers a
// rule again from what it finds. ``missing`` is missing_images' answer,
// for a caller that has it already; without it the sweep is made here,
// unreported. ``progress`` counts over the missing images.
int silently_resolve(Project& project, const std::string& project_dir,
                     const CandidateVerifier& verify,
                     const RelocateProgress& progress = {},
                     size_t sample_every = 100,
                     const std::vector<std::string>* missing = nullptr);

// -- one file located by hand ------------------------------------------------

struct PrefixRule {
    std::string old_prefix;
    std::string new_prefix;
    bool operator==(const PrefixRule&) const = default;
};

// The change of prefix that takes ``old_path`` to ``new_path``: what is
// left of each when the parts they share at the end are taken off.
// nullopt when even the file names differ.
std::optional<PrefixRule> infer_prefix_rule(std::string_view old_path,
                                            std::string_view new_path);

// The rule applied to one path: its place under the new prefix, when the
// path begins with the old prefix and a file is there. nullopt otherwise.
std::optional<std::string> apply_prefix_rule(std::string_view missing_path,
                                             const PrefixRule& rule);

// -- a folder searched by name -----------------------------------------------

// {file name in lower case: the files of that name}, each in the order
// the walk met them.
using BasenameIndex = std::map<std::string, std::vector<std::string>>;

// One walk of ``base_dir``, keeping the files whose lower-cased name is in
// ``wanted_names``. ``progress`` is called once per folder with the files
// seen and the names matched so far.
BasenameIndex build_basename_index(
    const std::string& base_dir, const std::set<std::string>& wanted_names,
    const std::function<void(size_t files_seen, size_t matches)>& progress =
        {});

// The lower-cased file names of ``images``: what to walk a folder for.
std::set<std::string> wanted_names(
    const std::vector<const ImageEntry*>& images);

enum class ResolutionStatus { Found, Ambiguous, Missing };

// The Python app's word for a status: "found", "ambiguous", "missing".
const char* status_name(ResolutionStatus status);

// Where one missing image ended up after a matching pass.
struct Resolution {
    std::string old_path;
    ResolutionStatus status = ResolutionStatus::Missing;
    std::optional<std::string> new_path;        // set when Found
    std::string note;
};

// Each missing image against the index. One verified candidate is the
// image. Of several, the one that shares strictly the longest tail with
// the old path; a tie stays Ambiguous. And one file cannot be two images:
// when several images matched the same file it goes to the one whose old
// path agrees strictly best, or to none of them.
std::vector<Resolution> match_missing(
    const std::vector<const ImageEntry*>& images, const BasenameIndex& index,
    const CandidateVerifier& verify, const RelocateProgress& progress = {});

// The rule from one located file (``old_path`` now at ``new_path``)
// applied to every image: what the Locate Missing Images window does
// with "Locate one file...". The located file itself is always verified;
// siblings on the first few and then one in ``sample_every``, and a
// sampled failure abandons the rule: everything after it is Missing, not
// trusted. ``progress`` is called every 25 images.
std::vector<Resolution> relocate_by_prefix(
    const std::vector<const ImageEntry*>& images, const std::string& old_path,
    const std::string& new_path, const CandidateVerifier& verify,
    size_t sample_every = 100, const RelocateProgress& progress = {});

// -- what the Locate Missing Images window says ------------------------------

std::string locate_intro(size_t missing_count);
std::string searching_status(size_t files_seen, size_t matches);
std::string verifying_status(size_t done, size_t total);
std::string applying_status(size_t done, size_t total);
// The Result column of one image, and that cell's tooltip ("" unless
// Found).
std::string result_text(const Resolution& resolution);
std::string result_tooltip(const Resolution& resolution);
// "Apply (3 found)"; the button is enabled when the number is not 0.
std::string apply_caption(size_t found);
// The Found entries, one per old path (the last result for a path, at
// the place of its first), for the caller to apply.
std::vector<Resolution> found_resolutions(
    const std::vector<Resolution>& results);

// -- what the Remove Missing Images window says ------------------------------

std::string remove_intro(size_t missing_count);
// The warning under it: louder when every image of the project is missing
// (a drive that is not connected makes every image on it missing).
std::string remove_warning(size_t missing_count, size_t project_image_count);

struct RemovalCounts {
    size_t images = 0;
    size_t labels = 0;
    bool operator==(const RemovalCounts&) const = default;
};
// What removing the images at ``chosen_paths`` comes to.
RemovalCounts removal_counts(const std::vector<const ImageEntry*>& images,
                             const std::vector<std::string>& chosen_paths);
// "Remove 2 Image(s) and 7 Label(s)", or "Remove" (and disabled) for none.
std::string remove_caption(const RemovalCounts& counts);

}  // namespace geolabeller
