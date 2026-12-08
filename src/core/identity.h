#pragma once

#include <string>
#include <string_view>

#include "core/json.h"

namespace geolabeller {

// A new random identifier, as Python's str(uuid.uuid4()):
// "3b1e6a0c-5d2f-4c1a-9e7b-0f4d2a6c8e10".
std::string new_uuid();

// A user name as stored: trimmed, single-line, at most 64 characters.
std::string clean_user_name(std::string_view name);

// Now, in UTC, as an attribution writes it: "2026-12-07T21:30:05Z".
std::string utc_now();

// {"by": user, "at": now}, or null when ``user`` is empty: nothing is
// stamped while no user name is set, so an attribution always names a
// known person.
Json stamp(std::string_view user);

// An attribution read from a file, keeping only the well-formed entries:
// {field: {"by": name, "at": time}}, in the order read.
Json valid_attribution(const Json& data);

}  // namespace geolabeller
