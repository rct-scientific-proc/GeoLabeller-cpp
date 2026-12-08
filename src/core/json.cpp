#include "core/json.h"

namespace geolabeller {

std::string dump_as_python(const Json& value) {
    return value.dump(2, ' ', true);
}

std::string dump_canonical(const Json& value) {
    // nlohmann::json keeps its keys sorted; the conversion sorts every
    // object, at every depth.
    const nlohmann::json sorted = value;
    return sorted.dump(-1, ' ', true);
}

}  // namespace geolabeller
