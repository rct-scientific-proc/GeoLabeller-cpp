#pragma once

// Expected values that only a run on Windows can meet.
//
// Nearly every expected value in these tests came out of the Python app,
// run on Windows. Most hold on any system. Some are Windows' own:
//
//   paths     spelled with backslashes and drive letters and compared in
//             lower case, as os.path does there, and what follows from the
//             spelling: a key, a file name made from a hash of it, the
//             order of a folder's entries;
//   messages  the sentence Windows gives for a file that cannot be opened
//             or made, and the names it refuses for a folder;
//   maths     the last digit of atan2, of hypot and of a map projection.
//             It is the C runtime's, and Microsoft's and glibc do not
//             always agree on it.
//
// A test case that compares against such values starts with one of the
// macros below. On Windows they do nothing. On another system the case is
// reported as skipped, with the reason, where it would otherwise fail on a
// difference that says nothing about the program.
//
// A result that matters on another system gets expected values of its own
// there (test_relocate.cpp has such a case), not a wider tolerance here.

#include <catch2/catch_test_macros.hpp>

#ifdef _WIN32
#define WINDOWS_VALUES(reason) static_cast<void>(0)
#else
#define WINDOWS_VALUES(reason) \
    SKIP("The expected values were made on Windows and are its own: " reason)
#endif

#define WINDOWS_PATHS() \
    WINDOWS_VALUES("paths in its spelling, compared as it compares them.")
#define WINDOWS_MESSAGES() \
    WINDOWS_VALUES("its sentences for a file error and its rules for a name.")
#define WINDOWS_MATHS() \
    WINDOWS_VALUES("the last digit of its C runtime's atan2, hypot or projection.")
