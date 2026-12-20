#pragma once

// Which set a group's images are for: train, validate or test.
//
// Software that trains a classifier on a project's labels has to be told
// which imagery to train on, which to validate on and which to keep back
// for the test. That is said per group of the layer tree, and kept in the
// project file (format 5.4) under "group_splits", keyed by project group
// path:
//
//     "group_splits": {"survey_a": "train",
//                      "survey_a/pass_3": "validate",
//                      "survey_b": "test"}
//
// A group's set is the set of every image in it and in its sub-groups. A
// sub-group may name another set of its own, or "none" to be in no set
// while a group above it is in one. Only groups that say something of
// their own have an entry: a group whose choice is simply what it would
// inherit has none.

#include <array>
#include <map>
#include <string>
#include <string_view>

#include "core/json.h"

namespace geolabeller {

inline constexpr std::string_view kSplitTrain = "train";
inline constexpr std::string_view kSplitValidate = "validate";
inline constexpr std::string_view kSplitTest = "test";
// In no set, said outright: only ever stored under a group that is in one.
inline constexpr std::string_view kSplitNone = "none";

// Everything a group may be given, in the order every menu lists them: the
// three sets, then none.
inline constexpr std::array<std::string_view, 4> kSplitChoices = {
    kSplitTrain, kSplitValidate, kSplitTest, kSplitNone};

// One of the three sets.
bool is_split(std::string_view word);
// One of the three sets, or "none".
bool is_split_choice(std::string_view word);
// As a person reads it: "Train", "Validate", "Test", "None"; empty for a
// word that is no choice.
std::string_view split_title(std::string_view choice);

// The set of each group that says something of its own, by project group
// path. Ordered by path, as the file lists them.
using SplitsByGroup = std::map<std::string, std::string>;

// What a group is given, and the group that gives it.
struct GivenSplit {
    std::string split;      // one of kSplitChoices; empty when none says
    std::string group;      // the group whose entry it is
    bool operator==(const GivenSplit&) const = default;
};

// What ``group_path`` is given: its own entry, else the nearest ancestor's.
// Both empty when no group at or above it has one.
GivenSplit resolve_split(const SplitsByGroup& by_group,
                         std::string_view group_path);

// The set the images of ``group_path`` are for: "train", "validate" or
// "test", or empty when they are in none.
std::string split_of(const SplitsByGroup& by_group,
                     std::string_view group_path);

// Give ``group_path`` a set - one of the three, or "none" (or empty) for no
// set - and say whether ``by_group`` changed. The group keeps an entry only
// when it says something the groups above it do not: picking what it would
// inherit anyway drops its own entry, and "none" is stored only under a
// group that is in a set. A word that is no choice, and no group, change
// nothing.
bool set_split(SplitsByGroup& by_group, std::string_view group_path,
               std::string_view split);

// The "group_splits" entry of a project file, parsed. An entry that is not
// one of the choices says nothing and is left out.
SplitsByGroup group_splits_from_json(const Json& data);
// And as the file holds it: by group path, in order.
Json group_splits_to_json(const SplitsByGroup& by_group);

// One line for the status bar after a group was given ``split``.
std::string describe_split(std::string_view group_path,
                           std::string_view split);

}  // namespace geolabeller
