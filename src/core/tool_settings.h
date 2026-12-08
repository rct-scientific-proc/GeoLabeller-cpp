#pragma once

// Where the tools keep what the user last chose: Import Options (what
// happens to a label brought in on top of one already here) and Clean
// Close Labels. The tools' own logic takes its options as arguments and
// reads no settings; these are the two ends of that.

#include "core/close_labels.h"
#include "core/duplicates.h"
#include "core/settings.h"

namespace geolabeller {

// File > Import Options: the standing answer and the distance. Whatever
// is stored comes back checked (an unknown policy is the default, the
// distance within its range).
DuplicateOptions import_options(const Settings& settings);
void remember_import_options(Settings& settings,
                             const DuplicateOptions& options);

// Labels > Clean Close Labels: the controls as they were left. The
// distance, until the user has set one, is the Import Options distance.
CloseLabelOptions close_label_options(const Settings& settings);
void remember_close_label_options(Settings& settings,
                                  const CloseLabelOptions& options);

}  // namespace geolabeller
