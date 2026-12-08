#include "raster/h5_writer.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <system_error>

#include <hdf5.h>
#include <lzf_filter.h>

#include "core/paths.h"
#include "core/python_text.h"
#include "raster/h5_plan.h"

namespace geolabeller::raster {

namespace {

// -- the library ----------------------------------------------------------------

// HDF5 is built without thread safety (vcpkg cannot make it so for a
// static Windows build): one lock over every call made here.
std::recursive_mutex& hdf5_lock() {
    static std::recursive_mutex lock;
    return lock;
}

// Once: no error stacks printed to the console (each failure is turned
// into a message instead), and h5py's LZF filter registered, so "lzf" is
// written and read as h5py does.
void init_library() {
    static std::once_flag once;
    std::call_once(once, [] {
        H5open();
        H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
        register_lzf();
    });
}

class Lock {
public:
    Lock() : guard_(hdf5_lock()) { init_library(); }

private:
    std::lock_guard<std::recursive_mutex> guard_;
};

// An HDF5 identifier, closed with its own function when it goes.
class Id {
public:
    using Closer = herr_t (*)(hid_t);
    Id() = default;
    Id(hid_t id, Closer closer) : id_(id), closer_(closer) {}
    ~Id() { reset(); }
    Id(Id&& other) noexcept : id_(other.id_), closer_(other.closer_) {
        other.id_ = H5I_INVALID_HID;
    }
    Id& operator=(Id&& other) noexcept {
        if (this != &other) {
            reset();
            id_ = other.id_;
            closer_ = other.closer_;
            other.id_ = H5I_INVALID_HID;
        }
        return *this;
    }
    Id(const Id&) = delete;
    Id& operator=(const Id&) = delete;

    void reset() {
        if (id_ >= 0 && closer_ != nullptr) closer_(id_);
        id_ = H5I_INVALID_HID;
    }
    hid_t get() const { return id_; }
    explicit operator bool() const { return id_ >= 0; }

private:
    hid_t id_ = H5I_INVALID_HID;
    Closer closer_ = nullptr;
};

herr_t note_entry(unsigned, const H5E_error2_t* entry, void* data) {
    auto* descriptions = static_cast<std::vector<std::string>*>(data);
    descriptions->push_back(entry->desc != nullptr ? entry->desc : "");
    return 0;
}

// The message h5py raises for the error HDF5 just reported: the API
// call's description, capitalised as Python's str.capitalize() does, and
// the innermost cause in brackets ("Unable to synchronously open file
// (file signature not found)").
std::string stack_message(const std::string& fallback) {
    std::vector<std::string> descriptions;
    H5Ewalk2(H5E_DEFAULT, H5E_WALK_DOWNWARD, note_entry, &descriptions);
    H5Eclear2(H5E_DEFAULT);
    if (descriptions.empty()) return fallback;
    std::string top = descriptions.front();
    for (char& c : top) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (!top.empty()) {
        top[0] = static_cast<char>(
            std::toupper(static_cast<unsigned char>(top[0])));
    }
    const std::string& bottom = descriptions.back();
    std::string message = top + " (" + bottom + ")";
    // An error the system gave a number to is raised as an OSError that
    // carries it: "[Errno 2] Unable to synchronously create file (...)".
    const std::string marker = "errno = ";
    const size_t at = bottom.find(marker);
    if (at != std::string::npos) {
        size_t end = at + marker.size();
        while (end < bottom.size() &&
               std::isdigit(static_cast<unsigned char>(bottom[end]))) {
            ++end;
        }
        const std::string number =
            bottom.substr(at + marker.size(), end - at - marker.size());
        if (!number.empty() && number != "0") {
            message = "[Errno " + number + "] " + message;
        }
    }
    return message;
}

[[noreturn]] void fail(const std::string& fallback) {
    throw H5ExportError(stack_message(fallback));
}

void check(herr_t status, const char* what) {
    if (status < 0) fail(what);
}

Id checked(hid_t id, Id::Closer closer, const char* what) {
    if (id < 0) fail(what);
    return Id(id, closer);
}

// -- types, as h5py makes them from numpy's --------------------------------------

// numpy's bool: an enum over an 8-bit integer, FALSE 0 and TRUE 1.
Id bool_type() {
    Id type = checked(H5Tenum_create(H5T_NATIVE_INT8), H5Tclose,
                      "the bool type could not be made");
    signed char value = 0;
    H5Tenum_insert(type.get(), "FALSE", &value);
    value = 1;
    H5Tenum_insert(type.get(), "TRUE", &value);
    return type;
}

// h5py.string_dtype("utf-8"): variable-length, UTF-8, null-terminated.
Id text_type() {
    Id type = checked(H5Tcopy(H5T_C_S1), H5Tclose,
                      "the text type could not be made");
    H5Tset_size(type.get(), H5T_VARIABLE);
    H5Tset_cset(type.get(), H5T_CSET_UTF8);
    return type;
}

// numpy's float16 as h5py describes it: IEEE single precision cut down to
// a sign, 5 exponent bits (bias 15) and 10 mantissa bits, little-endian.
Id half_type() {
    Id type = checked(H5Tcopy(H5T_IEEE_F32BE), H5Tclose,
                      "the float16 type could not be made");
    H5Tset_fields(type.get(), 15, 10, 5, 0, 10);
    H5Tset_size(type.get(), 2);
    H5Tset_ebias(type.get(), 15);
    H5Tset_order(type.get(), H5T_ORDER_LE);
    return type;
}

Id copy_type(hid_t predefined) {
    return checked(H5Tcopy(predefined), H5Tclose, "a type could not be made");
}

Id pixel_type(const std::string& pixel_dtype) {
    if (pixel_dtype == "float32") return copy_type(H5T_IEEE_F32LE);
    if (pixel_dtype == "float16") return half_type();
    return copy_type(H5T_STD_U8LE);
}

size_t pixel_itemsize(const std::string& pixel_dtype) {
    if (pixel_dtype == "float32") return 4;
    if (pixel_dtype == "float16") return 2;
    return 1;
}

bool is_bool_enum(hid_t type) {
    if (H5Tget_class(type) != H5T_ENUM || H5Tget_size(type) != 1 ||
        H5Tget_nmembers(type) != 2) {
        return false;
    }
    char* first = H5Tget_member_name(type, 0);
    char* second = H5Tget_member_name(type, 1);
    const bool named = first != nullptr && second != nullptr &&
                       std::string(first) == "FALSE" &&
                       std::string(second) == "TRUE";
    H5free_memory(first);
    H5free_memory(second);
    if (!named) return false;
    signed char values[2] = {0, 0};
    H5Tget_member_value(type, 0, &values[0]);
    H5Tget_member_value(type, 1, &values[1]);
    return values[0] == 0 && values[1] == 1;
}

// numpy's name for the type h5py reads ``type`` as - what str(dtype)
// says, for the messages and for the pixel type a file reports.
std::string numpy_name(hid_t type) {
    const H5T_class_t kind = H5Tget_class(type);
    const size_t size = H5Tget_size(type);
    const bool big = H5Tget_order(type) == H5T_ORDER_BE;
    const auto sized = [&](const char* letter, const char* word) {
        if (big && size > 1) return std::string(">") + letter +
                                    std::to_string(size);
        return std::string(word) + std::to_string(size * 8);
    };
    if (kind == H5T_ENUM && is_bool_enum(type)) return "bool";
    if (kind == H5T_INTEGER || kind == H5T_ENUM || kind == H5T_BITFIELD) {
        const bool is_signed = kind != H5T_BITFIELD &&
                               H5Tget_sign(type) == H5T_SGN_2;
        return is_signed ? sized("i", "int") : sized("u", "uint");
    }
    if (kind == H5T_FLOAT) return sized("f", "float");
    if (kind == H5T_STRING) {
        if (H5Tis_variable_str(type) > 0) return "object";
        return "|S" + std::to_string(size);
    }
    return "void" + std::to_string(size * 8);
}

// The kind of numpy dtype h5py reads ``type`` as: b(ool), i(nt),
// u(nsigned), f(loat), or another letter for what is none of those.
char numpy_kind(hid_t type) {
    const H5T_class_t kind = H5Tget_class(type);
    if (kind == H5T_ENUM && is_bool_enum(type)) return 'b';
    if (kind == H5T_BITFIELD) return 'u';
    if (kind == H5T_INTEGER || kind == H5T_ENUM) {
        return H5Tget_sign(type) == H5T_SGN_2 ? 'i' : 'u';
    }
    if (kind == H5T_FLOAT) return 'f';
    if (kind == H5T_STRING) return 'S';
    return 'V';
}

// -- what a file holds ---------------------------------------------------------

bool exists(hid_t location, const std::string& name) {
    return H5Lexists(location, name.c_str(), H5P_DEFAULT) > 0;
}

bool is_dataset(hid_t location, const std::string& name) {
    if (!exists(location, name)) return false;
    H5O_info2_t info;
    if (H5Oget_info_by_name3(location, name.c_str(), &info, H5O_INFO_BASIC,
                             H5P_DEFAULT) < 0) {
        H5Eclear2(H5E_DEFAULT);
        return false;
    }
    return info.type == H5O_TYPE_DATASET;
}

Id open_dataset(hid_t file, const std::string& name) {
    return checked(H5Dopen2(file, name.c_str(), H5P_DEFAULT), H5Dclose,
                   ("Unable to open dataset " + name).c_str());
}

// A dataset's size along each axis, and its largest (-1: unlimited).
struct Extent {
    std::vector<hsize_t> dims;
    std::vector<hsize_t> maxdims;
};

Extent extent_of(hid_t dataset) {
    Id space = checked(H5Dget_space(dataset), H5Sclose,
                       "the dataset's extent could not be read");
    const int rank = H5Sget_simple_extent_ndims(space.get());
    Extent out;
    if (rank <= 0) return out;
    out.dims.resize(static_cast<size_t>(rank));
    out.maxdims.resize(static_cast<size_t>(rank));
    H5Sget_simple_extent_dims(space.get(), out.dims.data(),
                              out.maxdims.data());
    return out;
}

std::int64_t rows_of(hid_t file, const std::string& name) {
    Id dataset = open_dataset(file, name);
    const Extent extent = extent_of(dataset.get());
    return extent.dims.empty() ? 0
                               : static_cast<std::int64_t>(extent.dims[0]);
}

const std::vector<std::string>& string_columns() {
    static const std::vector<std::string> names = {"locations", "object_ids"};
    return names;
}

// The aligned numeric columns, in groups made together: name, and the
// "unset" every row reads as before the group was made.
struct NumericColumn {
    const char* name;
    const char* dtype;      // uint8, float32, bool or uint32
};
struct NumericGroup {
    const char* name;
    std::vector<NumericColumn> columns;
};
const std::vector<NumericGroup>& numeric_groups() {
    static const std::vector<NumericGroup> groups = {
        {"confidence", {{"confidence", "uint8"}}},
        {"orientation",
         {{"orientation_px_rad", "float32"},
          {"orientation_deg", "float32"},
          {"orientation_derived", "bool"}}},
        {"nodata", {{"nodata_filled", "uint32"}}},
    };
    return groups;
}

std::vector<std::string> numeric_columns() {
    std::vector<std::string> names;
    for (const NumericGroup& group : numeric_groups()) {
        for (const NumericColumn& column : group.columns) {
            names.push_back(column.name);
        }
    }
    return names;
}

// Every dataset an append grows (classes is written again whole).
std::vector<std::string> grown_on_append() {
    std::vector<std::string> names = {"images",      "labels",
                                      "gt",          "split",
                                      "mask_pixels", "mask_sample",
                                      "mask_names"};
    for (const std::string& name : string_columns()) names.push_back(name);
    for (const std::string& name : numeric_columns()) names.push_back(name);
    return names;
}

std::string refusal_of(hid_t file) {
    for (const std::string& name : grown_on_append()) {
        if (!exists(file, name)) continue;
        Id dataset = open_dataset(file, name);
        const Extent extent = extent_of(dataset.get());
        if (extent.maxdims.empty() || extent.maxdims[0] != H5S_UNLIMITED) {
            return kFixedSizeRefusal;
        }
    }
    return "";
}

// -- making datasets as h5py does ---------------------------------------------

// h5py's link creation: missing groups made on the way, the name marked
// UTF-8 when it is not plain ASCII.
Id link_plist(const std::string& name) {
    Id plist = checked(H5Pcreate(H5P_LINK_CREATE), H5Pclose,
                       "a property list could not be made");
    H5Pset_create_intermediate_group(plist.get(), 1);
    const bool ascii = std::all_of(name.begin(), name.end(), [](char c) {
        return static_cast<unsigned char>(c) < 0x80;
    });
    H5Pset_char_encoding(plist.get(),
                         ascii ? H5T_CSET_ASCII : H5T_CSET_UTF8);
    return plist;
}

// A new dataset as h5py's create_dataset makes it: ``dims`` now,
// unlimited along the first axis when ``resizable`` (else fixed at dims),
// chunked by ``chunks`` (empty: contiguous), compressed as asked, with
// ``fill`` (in the dataset's type) where given, and no modification times
// recorded (h5py's track_times=False).
Id create_dataset(hid_t file, const std::string& name, hid_t type,
                  const std::vector<hsize_t>& dims, bool resizable,
                  const std::vector<hsize_t>& chunks,
                  const std::string& compression = {},
                  const void* fill = nullptr) {
    std::vector<hsize_t> maxdims = dims;
    if (resizable && !maxdims.empty()) maxdims[0] = H5S_UNLIMITED;
    Id space = checked(
        H5Screate_simple(static_cast<int>(dims.size()), dims.data(),
                         maxdims.data()),
        H5Sclose, "a dataspace could not be made");
    Id dcpl = checked(H5Pcreate(H5P_DATASET_CREATE), H5Pclose,
                      "a property list could not be made");
    if (!chunks.empty()) {
        check(H5Pset_chunk(dcpl.get(), static_cast<int>(chunks.size()),
                           chunks.data()),
              "the chunk shape could not be set");
    }
    if (compression == "gzip") {
        check(H5Pset_deflate(dcpl.get(), 4), "gzip could not be set");
    } else if (compression == "lzf") {
        check(H5Pset_filter(dcpl.get(), H5PY_FILTER_LZF, H5Z_FLAG_OPTIONAL, 0,
                            nullptr),
              "lzf could not be set");
    }
    if (fill != nullptr) {
        check(H5Pset_fill_value(dcpl.get(), type, fill),
              "the fill value could not be set");
    }
    H5Pset_obj_track_times(dcpl.get(), 0);
    H5Pset_attr_creation_order(dcpl.get(), 0);
    Id links = link_plist(name);
    return checked(H5Dcreate2(file, name.c_str(), type, space.get(),
                              links.get(), dcpl.get(), H5P_DEFAULT),
                   H5Dclose, ("Unable to create dataset " + name).c_str());
}

// Grows ``name`` to start + count rows and writes rows start.. from
// ``data`` (in ``memory_type``): h5py's resize(), then a slice assigned.
void write_rows(hid_t file, const std::string& name, std::int64_t start,
                std::int64_t count, hid_t memory_type, const void* data) {
    Id dataset = open_dataset(file, name);
    Extent extent = extent_of(dataset.get());
    if (extent.dims.empty()) fail("Unable to resize " + name);
    extent.dims[0] = static_cast<hsize_t>(start + count);
    check(H5Dset_extent(dataset.get(), extent.dims.data()),
          ("Unable to resize " + name).c_str());
    if (count <= 0) return;
    Id file_space = checked(H5Dget_space(dataset.get()), H5Sclose,
                            "the dataset's extent could not be read");
    std::vector<hsize_t> offset(extent.dims.size(), 0);
    std::vector<hsize_t> shape = extent.dims;
    offset[0] = static_cast<hsize_t>(start);
    shape[0] = static_cast<hsize_t>(count);
    check(H5Sselect_hyperslab(file_space.get(), H5S_SELECT_SET, offset.data(),
                              nullptr, shape.data(), nullptr),
          "the rows could not be selected");
    Id memory_space =
        checked(H5Screate_simple(static_cast<int>(shape.size()), shape.data(),
                                 nullptr),
                H5Sclose, "a dataspace could not be made");
    check(H5Dwrite(dataset.get(), memory_type, memory_space.get(),
                   file_space.get(), H5P_DEFAULT, data),
          ("Unable to write " + name).c_str());
}

void write_text_rows(hid_t file, const std::string& name, std::int64_t start,
                     const std::vector<std::string>& values) {
    std::vector<const char*> pointers;
    pointers.reserve(values.size());
    for (const std::string& value : values) pointers.push_back(value.c_str());
    Id type = text_type();
    write_rows(file, name, start, static_cast<std::int64_t>(values.size()),
               type.get(), pointers.data());
}

// -- attributes ------------------------------------------------------------------

Id root_of(hid_t file) {
    return checked(H5Gopen2(file, "/", H5P_DEFAULT), H5Gclose,
                   "the file's root could not be opened");
}

// Sets the file's attribute ``name`` (an old one of that name goes):
// ``count`` values of ``type``, or one in a scalar when count is 0.
void set_attribute(hid_t file, const char* name, hid_t type, size_t count,
                   const void* data) {
    Id root = root_of(file);
    if (H5Aexists(root.get(), name) > 0) {
        check(H5Adelete(root.get(), name), "Unable to delete attribute");
    }
    const hsize_t dims[1] = {count};
    Id space = count == 0
                   ? checked(H5Screate(H5S_SCALAR), H5Sclose,
                             "a dataspace could not be made")
                   : checked(H5Screate_simple(1, dims, nullptr), H5Sclose,
                             "a dataspace could not be made");
    Id attribute =
        checked(H5Acreate2(root.get(), name, type, space.get(), H5P_DEFAULT,
                           H5P_DEFAULT),
                H5Aclose, "Unable to create attribute");
    check(H5Awrite(attribute.get(), type, data),
          "Unable to write attribute");
}

void set_int_attribute(hid_t file, const char* name, std::int64_t value) {
    set_attribute(file, name, H5T_NATIVE_INT64, 0, &value);
}

// An attribute's values as numbers (an enum, h5py's bool among them, by
// its integer values), with how many axes it has (0: a scalar); nullopt
// for one that holds no numbers (text, a compound) or cannot be read.
struct Numbers {
    std::vector<double> values;
    int rank = 0;
    std::string type_name;      // numpy's, for a message
    bool is_bool = false;
};

std::optional<Numbers> read_numbers(hid_t attribute) {
    Id type = checked(H5Aget_type(attribute), H5Tclose,
                      "the attribute's type could not be read");
    Id space = checked(H5Aget_space(attribute), H5Sclose,
                       "the attribute's extent could not be read");
    const H5S_class_t shape = H5Sget_simple_extent_type(space.get());
    if (shape == H5S_NULL) return std::nullopt;
    Numbers out;
    out.rank = H5Sget_simple_extent_ndims(space.get());
    const hssize_t count = H5Sget_simple_extent_npoints(space.get());
    if (count < 0) return std::nullopt;
    out.type_name = numpy_name(type.get());
    const H5T_class_t kind = H5Tget_class(type.get());
    out.values.resize(static_cast<size_t>(count));
    if (kind == H5T_INTEGER || kind == H5T_FLOAT) {
        if (H5Aread(attribute, H5T_NATIVE_DOUBLE, out.values.data()) < 0) {
            H5Eclear2(H5E_DEFAULT);
            return std::nullopt;
        }
        return out;
    }
    if (kind == H5T_ENUM) {
        // Read as stored, then each value widened from its base integer
        // (HDF5 converts in place, so the buffer holds the wider form).
        Id base = checked(H5Tget_super(type.get()), H5Tclose,
                          "the enum's base could not be read");
        const size_t size = H5Tget_size(type.get());
        std::vector<unsigned char> buffer(std::max(size, sizeof(double)) *
                                          static_cast<size_t>(count));
        if (H5Aread(attribute, type.get(), buffer.data()) < 0 ||
            H5Tconvert(base.get(), H5T_NATIVE_DOUBLE,
                       static_cast<size_t>(count), buffer.data(), nullptr,
                       H5P_DEFAULT) < 0) {
            H5Eclear2(H5E_DEFAULT);
            return std::nullopt;
        }
        std::memcpy(out.values.data(), buffer.data(),
                    sizeof(double) * static_cast<size_t>(count));
        out.is_bool = is_bool_enum(type.get());
        return out;
    }
    return std::nullopt;
}

std::optional<Numbers> attribute_numbers(hid_t file, const char* name) {
    Id root = root_of(file);
    if (H5Aexists(root.get(), name) <= 0) return std::nullopt;
    Id attribute = Id(H5Aopen(root.get(), name, H5P_DEFAULT), H5Aclose);
    if (!attribute) {
        H5Eclear2(H5E_DEFAULT);
        return std::nullopt;
    }
    return read_numbers(attribute.get());
}

bool has_attribute(hid_t file, const char* name) {
    Id root = root_of(file);
    return H5Aexists(root.get(), name) > 0;
}

// One value as float() or int() takes it from an attribute: a scalar, or
// an array of one (numpy converts those too); nullopt for anything else.
std::optional<double> single(const std::optional<Numbers>& numbers) {
    if (!numbers || numbers->values.size() != 1) return std::nullopt;
    return numbers->values[0];
}

// str() of an attribute's value, for the size message: "64", "64.0",
// "True", or "None" when there is none.
std::string spoken(const std::optional<Numbers>& numbers) {
    if (!numbers) return "None";
    if (numbers->rank != 0 || numbers->values.size() != 1) return "?";
    const double value = numbers->values[0];
    if (numbers->is_bool) return value != 0.0 ? "True" : "False";
    if (numbers->type_name.find("float") != std::string::npos) {
        return python_float_repr(value);
    }
    return std::to_string(static_cast<std::int64_t>(value));
}

// -- text datasets ------------------------------------------------------------------

// A text dataset's values as asstr() gives them: variable-length or
// fixed-length text (trailing NULs gone, as numpy's bytes lose them).
// Throws Python's TypeError words for a dataset that is not text.
std::vector<std::string> read_text(hid_t file, const std::string& name) {
    Id dataset = open_dataset(file, name);
    Id type = checked(H5Dget_type(dataset.get()), H5Tclose,
                      "the dataset's type could not be read");
    if (H5Tget_class(type.get()) != H5T_STRING) {
        throw H5ExportError(
            "dset.asstr() can only be used on datasets with an HDF5 string "
            "datatype");
    }
    Id space = checked(H5Dget_space(dataset.get()), H5Sclose,
                       "the dataset's extent could not be read");
    const hssize_t count = H5Sget_simple_extent_npoints(space.get());
    std::vector<std::string> out;
    if (count <= 0) return out;
    if (H5Tis_variable_str(type.get()) > 0) {
        // Read in the file's own type (its character set kept: HDF5 does
        // not convert between them).
        std::vector<char*> pointers(static_cast<size_t>(count), nullptr);
        check(H5Dread(dataset.get(), type.get(), H5S_ALL, H5S_ALL,
                      H5P_DEFAULT, pointers.data()),
              ("Unable to read " + name).c_str());
        for (char* value : pointers) out.emplace_back(value ? value : "");
        H5Treclaim(type.get(), space.get(), H5P_DEFAULT, pointers.data());
        return out;
    }
    const size_t size = H5Tget_size(type.get());
    std::vector<char> raw(size * static_cast<size_t>(count));
    check(H5Dread(dataset.get(), type.get(), H5S_ALL, H5S_ALL, H5P_DEFAULT,
                  raw.data()),
          ("Unable to read " + name).c_str());
    for (hssize_t i = 0; i < count; ++i) {
        std::string value(raw.data() + static_cast<size_t>(i) * size, size);
        while (!value.empty() && value.back() == '\0') value.pop_back();
        out.push_back(value);
    }
    return out;
}

// Python's words for the snippet size a file's attributes give.
std::string size_text(hid_t file) {
    return spoken(attribute_numbers(file, "height")) + "x" +
           spoken(attribute_numbers(file, "width")) + "x" +
           spoken(attribute_numbers(file, "channels"));
}

std::int64_t attribute_int(hid_t file, const char* name) {
    const std::optional<double> value = single(attribute_numbers(file, name));
    if (!value) return -1;
    return static_cast<std::int64_t>(*value);
}

}  // namespace

// -- half precision ----------------------------------------------------------------

std::uint16_t half_bits(float value) {
    // numpy's npy_floatbits_to_halfbits, its rounding to even included.
    const std::uint32_t f = std::bit_cast<std::uint32_t>(value);
    const auto sign = static_cast<std::uint16_t>((f & 0x80000000u) >> 16);
    std::uint32_t f_exp = f & 0x7f800000u;
    std::uint32_t f_sig = 0;
    if (f_exp >= 0x47800000u) {
        if (f_exp == 0x7f800000u) {
            f_sig = f & 0x007fffffu;
            if (f_sig != 0) {
                auto nan = static_cast<std::uint16_t>(0x7c00u + (f_sig >> 13));
                if (nan == 0x7c00u) ++nan;
                return static_cast<std::uint16_t>(sign + nan);
            }
            return static_cast<std::uint16_t>(sign + 0x7c00u);
        }
        return static_cast<std::uint16_t>(sign + 0x7c00u);
    }
    if (f_exp <= 0x38000000u) {
        if (f_exp < 0x33000000u) return sign;
        f_exp >>= 23;
        f_sig = 0x00800000u + (f & 0x007fffffu);
        f_sig >>= (113 - f_exp);
        if (((f_sig & 0x00003fffu) != 0x00001000u) || (f & 0x000007ffu)) {
            f_sig += 0x00001000u;
        }
        return static_cast<std::uint16_t>(sign + (f_sig >> 13));
    }
    const auto h_exp = static_cast<std::uint16_t>((f_exp - 0x38000000u) >> 13);
    f_sig = f & 0x007fffffu;
    if ((f_sig & 0x00003fffu) != 0x00001000u) f_sig += 0x00001000u;
    auto h_sig = static_cast<std::uint16_t>(f_sig >> 13);
    h_sig = static_cast<std::uint16_t>(h_sig + h_exp);
    return static_cast<std::uint16_t>(sign + h_sig);
}

// -- reading a file's settings ----------------------------------------------------

namespace {

std::string compression_of(hid_t dataset) {
    Id dcpl = checked(H5Dget_create_plist(dataset), H5Pclose,
                      "the dataset's properties could not be read");
    const int filters = H5Pget_nfilters(dcpl.get());
    std::set<H5Z_filter_t> found;
    for (int i = 0; i < filters; ++i) {
        unsigned flags = 0;
        size_t count = 0;
        unsigned config = 0;
        char name[64] = {};
        found.insert(H5Pget_filter2(dcpl.get(), static_cast<unsigned>(i),
                                    &flags, &count, nullptr, sizeof(name),
                                    name, &config));
    }
    // h5py's Dataset.compression: the first of these three it holds.
    if (found.count(H5Z_FILTER_DEFLATE)) return "gzip";
    if (found.count(H5PY_FILTER_LZF)) return "lzf";
    if (found.count(H5Z_FILTER_SZIP)) return "szip";
    return "";
}

std::optional<H5Settings> settings_of(hid_t file) {
    if (!is_dataset(file, "images")) return std::nullopt;
    Id images = open_dataset(file, "images");
    const Extent extent = extent_of(images.get());
    if (extent.dims.size() != 4) return std::nullopt;
    H5Settings settings;
    settings.height = static_cast<int>(extent.dims[1]);
    settings.width = static_cast<int>(extent.dims[2]);
    settings.channels = static_cast<int>(extent.dims[3]);
    {
        Id dcpl = checked(H5Dget_create_plist(images.get()), H5Pclose,
                          "the dataset's properties could not be read");
        if (H5Pget_layout(dcpl.get()) == H5D_CHUNKED) {
            hsize_t chunks[4] = {};
            H5Pget_chunk(dcpl.get(), 4, chunks);
            settings.chunk = static_cast<int>(chunks[0]);
        }
    }
    settings.compression = compression_of(images.get());
    {
        Id type = checked(H5Dget_type(images.get()), H5Tclose,
                          "the dataset's type could not be read");
        settings.pixel_dtype = numpy_name(type.get());
    }
    // float(), bool(), int() of what was recorded: a value that is no
    // number makes the whole file one without settings, as Python's
    // exception does.
    if (has_attribute(file, "overlap")) {
        const auto value = single(attribute_numbers(file, "overlap"));
        if (!value) return std::nullopt;
        settings.overlap = *value;
    }
    if (has_attribute(file, "split_negatives")) {
        const auto value = single(attribute_numbers(file, "split_negatives"));
        if (!value) return std::nullopt;
        settings.split_negatives = *value != 0.0;
    }
    if (has_attribute(file, "negative_ratio")) {
        const auto numbers = attribute_numbers(file, "negative_ratio");
        // tuple(float(v) for v in ...): a list of numbers, not a scalar.
        if (!numbers || numbers->rank != 1) return std::nullopt;
        settings.negative_ratio = numbers->values;
    }
    if (has_attribute(file, "positive_offset")) {
        const auto value = single(attribute_numbers(file, "positive_offset"));
        if (!value || !std::isfinite(*value)) return std::nullopt;
        settings.positive_offset = static_cast<std::int64_t>(*value);
    }
    settings.refusal = refusal_of(file);
    return settings;
}

bool usable_file(const std::string& path) {
    if (path.empty()) return false;
    std::error_code failed;
    const auto native = from_utf8(path);
    if (!std::filesystem::exists(native, failed)) return false;
    const auto size = std::filesystem::file_size(native, failed);
    return !failed && size > 0;
}

}  // namespace

std::optional<H5Settings> read_settings(const std::string& path) {
    if (!usable_file(path)) return std::nullopt;
    Lock lock;
    try {
        Id file(H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT),
                H5Fclose);
        if (!file) {
            H5Eclear2(H5E_DEFAULT);
            return std::nullopt;
        }
        return settings_of(file.get());
    } catch (const H5ExportError&) {
        // A bad or locked file just has no settings.
        return std::nullopt;
    }
}

std::string fixed_size_refusal(const std::string& path) {
    if (!usable_file(path)) return "";
    Lock lock;
    try {
        Id file(H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT),
                H5Fclose);
        if (!file) {
            H5Eclear2(H5E_DEFAULT);
            return "";
        }
        return refusal_of(file.get());
    } catch (const H5ExportError&) {
        return "";
    }
}

// -- the writer --------------------------------------------------------------------

struct H5DatasetWriter::Impl {
    int height = 0;
    int width = 0;
    int channels = 0;
    std::vector<std::string> classes;
    std::string pixel_dtype;
    int chunk = kDefaultChunk;
    std::string compression;
    Id file;
    std::int64_t n = 0;
    size_t sample_bytes = 0;

    // Rows waiting to be written, column by column.
    std::vector<std::uint8_t> images;
    size_t buffered = 0;
    std::vector<std::uint16_t> labels;
    std::vector<std::int8_t> gt;
    std::vector<std::uint8_t> split;
    std::map<std::string, std::vector<std::string>> texts;
    std::vector<std::uint8_t> confidence;
    std::vector<double> px_rad;
    std::vector<double> deg;
    std::vector<std::int8_t> derived;
    std::vector<std::uint32_t> nodata;

    // The masks waiting, and the mask rows already in the file.
    std::vector<std::uint8_t> mask_pixels;
    std::vector<std::int64_t> mask_rows;
    std::vector<std::string> mask_names;
    std::int64_t mask_n = 0;

    // Which optional columns the file has.
    std::map<std::string, bool> has_text;
    std::map<std::string, bool> has_group;
    // Other tools' one-per-row columns, grown with the rows.
    std::vector<std::string> foreign;

    std::vector<std::string> added;
    std::vector<std::string> dropped;

    hid_t f() const { return file.get(); }

    void open(const std::string& path);
    // What follows the open: checked and taken on, or made; the settings
    // recorded.
    void prepare(bool already, const Storage& storage);
    void create();
    void write_classes();
    void validate_existing();
    void validate_alignment();
    void adopt_foreign_columns();
    void reconcile_classes(const std::vector<std::string>& existing);
    void flush();
    void flush_text(const std::string& name);
    void flush_group(const NumericGroup& group);
    void flush_masks();
    void ensure_mask_datasets();
};

void H5DatasetWriter::Impl::open(const std::string& path) {
    // h5py.File(path, "a"): opened to read and write, else made - an empty
    // file taken for none, as h5py takes it.
    std::error_code failed;
    const auto native = from_utf8(path);
    const bool there = std::filesystem::exists(native, failed);
    const bool empty = there && std::filesystem::file_size(native, failed) == 0;
    Id fapl = checked(H5Pcreate(H5P_FILE_ACCESS), H5Pclose,
                      "a property list could not be made");
    H5Pset_libver_bounds(fapl.get(), H5F_LIBVER_EARLIEST, H5F_LIBVER_LATEST);
    if (there && !empty) {
        file = Id(H5Fopen(path.c_str(), H5F_ACC_RDWR, fapl.get()), H5Fclose);
        if (!file) fail("Unable to open file");
        return;
    }
    file = Id(H5Fcreate(path.c_str(), empty ? H5F_ACC_TRUNC : H5F_ACC_EXCL,
                        H5P_DEFAULT, fapl.get()),
              H5Fclose);
    if (!file) fail("Unable to create file");
}

void H5DatasetWriter::Impl::create() {
    Id type = pixel_type(pixel_dtype);
    const auto h = static_cast<hsize_t>(height);
    const auto w = static_cast<hsize_t>(width);
    const auto c = static_cast<hsize_t>(channels);
    create_dataset(f(), "images", type.get(), {0, h, w, c}, true,
                   {static_cast<hsize_t>(chunk), h, w, c}, compression);
    const std::vector<hsize_t> meta = {static_cast<hsize_t>(kMetaChunk)};
    create_dataset(f(), "labels", H5T_NATIVE_UINT16, {0}, true, meta);
    Id boolean = bool_type();
    create_dataset(f(), "gt", boolean.get(), {0}, true, meta);
    create_dataset(f(), "split", H5T_NATIVE_UINT8, {0}, true, meta);
    set_int_attribute(f(), "height", height);
    set_int_attribute(f(), "width", width);
    set_int_attribute(f(), "channels", channels);
    write_classes();
}

void H5DatasetWriter::Impl::write_classes() {
    if (exists(f(), "classes")) {
        check(H5Ldelete(f(), "classes", H5P_DEFAULT),
              "Unable to delete classes");
    }
    Id type = text_type();
    // Contiguous and of fixed size: h5py's create_dataset(data=...).
    Id dataset = create_dataset(f(), "classes", type.get(),
                                {static_cast<hsize_t>(classes.size())}, false,
                                {});
    std::vector<const char*> pointers;
    for (const std::string& name : classes) pointers.push_back(name.c_str());
    if (!pointers.empty()) {
        check(H5Dwrite(dataset.get(), type.get(), H5S_ALL, H5S_ALL,
                       H5P_DEFAULT, pointers.data()),
              "Unable to write classes");
    }
}

void H5DatasetWriter::Impl::validate_existing() {
    if (attribute_int(f(), "height") != height ||
        attribute_int(f(), "width") != width ||
        attribute_int(f(), "channels") != channels) {
        throw H5ExportError(
            "Cannot append: the existing file's snippet size is " +
            size_text(f()) + ", not " + std::to_string(height) + "x" +
            std::to_string(width) + "x" + std::to_string(channels) + ".");
    }
    std::string existing_dtype;
    {
        Id dataset = open_dataset(f(), "images");
        Id type = checked(H5Dget_type(dataset.get()), H5Tclose,
                          "the dataset's type could not be read");
        existing_dtype = numpy_name(type.get());
    }
    if (existing_dtype != pixel_dtype) {
        throw H5ExportError(
            "Cannot append: the existing file stores " + existing_dtype +
            " pixels, not " + pixel_dtype +
            " - mixing the two would give the samples two different value "
            "scales.");
    }
    // Before the adoption and the class rewrite below: a refused file is
    // left exactly as found.
    const std::string refusal = refusal_of(f());
    if (!refusal.empty()) throw H5ExportError(refusal);
    validate_alignment();
    adopt_foreign_columns();
    const std::vector<std::string> existing =
        exists(f(), "classes") ? read_text(f(), "classes")
                               : std::vector<std::string>();
    if (existing != classes) reconcile_classes(existing);
}

void H5DatasetWriter::Impl::validate_alignment() {
    // Read by row index, the columns mean something only while they are
    // the same length. A flush that failed part way (a full disk) can
    // leave one short; appending would stack rows on the mismatch.
    const std::int64_t rows = rows_of(f(), "images");
    std::vector<std::string> names = {"labels", "gt", "split"};
    for (const std::string& name : string_columns()) names.push_back(name);
    for (const std::string& name : numeric_columns()) names.push_back(name);
    for (const std::string& name : names) {
        if (!exists(f(), name)) continue;
        const std::int64_t count = rows_of(f(), name);
        if (count != rows) {
            throw H5ExportError(
                "Cannot append: this file's datasets disagree about how many "
                "samples it holds - images has " + std::to_string(rows) +
                " but " + name + " has " + std::to_string(count) +
                ". It was probably left part-written by an export that "
                "failed mid-flush; export to a new file instead.");
        }
    }
}

namespace {

herr_t note_name(hid_t, const char* name, const H5L_info2_t*, void* data) {
    static_cast<std::vector<std::string>*>(data)->push_back(name);
    return 0;
}

std::vector<std::string> names_in(hid_t file) {
    std::vector<std::string> names;
    H5Literate2(file, H5_INDEX_NAME, H5_ITER_INC, nullptr, note_name, &names);
    return names;
}

}  // namespace

void H5DatasetWriter::Impl::adopt_foreign_columns() {
    // Another tool's one-per-row columns - the trainer's ``removed`` - are
    // kept in step: grown with the images, new rows given zero. Left short,
    // the trainer refused the whole file after the first append.
    const std::int64_t rows = rows_of(f(), "images");
    std::set<std::string> own = {"images",      "classes",     "labels",
                                 "gt",          "split",       "mask_pixels",
                                 "mask_sample", "mask_names"};
    for (const std::string& name : string_columns()) own.insert(name);
    for (const std::string& name : numeric_columns()) own.insert(name);
    foreign.clear();
    for (const std::string& name : names_in(f())) {
        if (own.count(name) || !is_dataset(f(), name)) continue;
        Id dataset = open_dataset(f(), name);
        const Extent extent = extent_of(dataset.get());
        Id type = checked(H5Dget_type(dataset.get()), H5Tclose,
                          "the dataset's type could not be read");
        const char kind = numpy_kind(type.get());
        if (extent.dims.size() != 1 ||
            std::string("biuf").find(kind) == std::string::npos) {
            continue;
        }
        const auto count = static_cast<std::int64_t>(extent.dims[0]);
        if (count != rows) {
            throw H5ExportError(
                "Cannot append: this file's datasets disagree about how many "
                "samples it holds - images has " + std::to_string(rows) +
                " but " + name + " has " + std::to_string(count) +
                "; export to a new file instead.");
        }
        if (extent.maxdims[0] != H5S_UNLIMITED) {
            // Written at a fixed size (another tool's plain assignment):
            // made resizable, as this writer's own columns are - the
            // values kept, the type kept, anything else (attributes,
            // compression) not, as h5py's re-creation leaves it.
            const size_t size = H5Tget_size(type.get());
            std::vector<unsigned char> data(size * static_cast<size_t>(count));
            if (count > 0) {
                check(H5Dread(dataset.get(), type.get(), H5S_ALL, H5S_ALL,
                              H5P_DEFAULT, data.data()),
                      ("Unable to read " + name).c_str());
            }
            Id kept = copy_type(type.get());
            dataset.reset();
            check(H5Ldelete(f(), name.c_str(), H5P_DEFAULT),
                  ("Unable to delete " + name).c_str());
            Id made = create_dataset(f(), name, kept.get(),
                                     {static_cast<hsize_t>(count)}, true,
                                     {static_cast<hsize_t>(kMetaChunk)});
            if (count > 0) {
                check(H5Dwrite(made.get(), kept.get(), H5S_ALL, H5S_ALL,
                               H5P_DEFAULT, data.data()),
                      ("Unable to write " + name).c_str());
            }
        }
        foreign.push_back(name);
    }
}

void H5DatasetWriter::Impl::reconcile_classes(
    const std::vector<std::string>& existing) {
    // labels holds indices into classes, so a class added anywhere - and
    // hard_negative is always last, so any class at all - renumbers what
    // follows it. Rows are mapped by name instead: safe across added,
    // inserted and reordered classes. A class gone from the project that
    // rows still use has no answer, and is refused.
    const bool has_labels = is_dataset(f(), "labels");
    const std::int64_t total = has_labels ? rows_of(f(), "labels") : 0;
    std::map<std::string, size_t> new_index;
    for (size_t i = 0; i < classes.size(); ++i) new_index[classes[i]] = i;
    std::vector<std::string> missing;
    for (const std::string& name : existing) {
        if (!new_index.count(name)) missing.push_back(name);
    }

    if (!missing.empty() && has_labels && total) {
        std::vector<std::int64_t> gone;
        for (const std::string& name : missing) {
            gone.push_back(static_cast<std::int64_t>(
                std::find(existing.begin(), existing.end(), name) -
                existing.begin()));
        }
        // Which of them a row uses, a block of labels at a time.
        std::set<std::int64_t> remaining(gone.begin(), gone.end());
        std::set<std::int64_t> found;
        Id dataset = open_dataset(f(), "labels");
        std::vector<std::int64_t> block;
        for (std::int64_t start = 0; start < total && !remaining.empty();
             start += kScanBlock) {
            const std::int64_t stop = std::min(start + kScanBlock, total);
            block.resize(static_cast<size_t>(stop - start));
            Id file_space = checked(H5Dget_space(dataset.get()), H5Sclose,
                                    "the labels could not be read");
            const hsize_t offset[1] = {static_cast<hsize_t>(start)};
            const hsize_t count[1] = {static_cast<hsize_t>(stop - start)};
            H5Sselect_hyperslab(file_space.get(), H5S_SELECT_SET, offset,
                                nullptr, count, nullptr);
            Id memory = checked(H5Screate_simple(1, count, nullptr), H5Sclose,
                                "a dataspace could not be made");
            check(H5Dread(dataset.get(), H5T_NATIVE_INT64, memory.get(),
                          file_space.get(), H5P_DEFAULT, block.data()),
                  "Unable to read labels");
            for (auto it = remaining.begin(); it != remaining.end();) {
                if (std::find(block.begin(), block.end(), *it) !=
                    block.end()) {
                    found.insert(*it);
                    it = remaining.erase(it);
                } else {
                    ++it;
                }
            }
        }
        std::vector<std::string> stranded;
        for (size_t i = 0; i < missing.size(); ++i) {
            if (found.count(gone[i])) stranded.push_back(missing[i]);
        }
        std::sort(stranded.begin(), stranded.end());
        if (!stranded.empty()) {
            std::string named;
            for (const std::string& name : stranded) {
                if (!named.empty()) named += ", ";
                named += python_repr(name);
            }
            throw H5ExportError(
                "Cannot append: the file has samples labelled " + named +
                ", which the project no longer has. Add the class back under "
                "the same name, or export to a new file.");
        }
    }

    // Classes no row uses just fall off the list.
    dropped = missing;
    added.clear();
    for (const std::string& name : classes) {
        if (std::find(existing.begin(), existing.end(), name) ==
            existing.end()) {
            added.push_back(name);
        }
    }

    if (has_labels && total && !existing.empty()) {
        std::vector<std::uint16_t> lut;
        bool identity = true;
        for (size_t i = 0; i < existing.size(); ++i) {
            const auto found = new_index.find(existing[i]);
            const auto index = static_cast<std::uint16_t>(
                found == new_index.end() ? 0 : found->second);
            lut.push_back(index);
            if (index != static_cast<std::uint16_t>(i)) identity = false;
        }
        if (!identity) {
            Id dataset = open_dataset(f(), "labels");
            std::vector<std::int64_t> block;
            std::vector<std::uint16_t> mapped;
            for (std::int64_t start = 0; start < total; start += kScanBlock) {
                const std::int64_t stop = std::min(start + kScanBlock, total);
                const hsize_t offset[1] = {static_cast<hsize_t>(start)};
                const hsize_t count[1] = {static_cast<hsize_t>(stop - start)};
                Id file_space = checked(H5Dget_space(dataset.get()), H5Sclose,
                                        "the labels could not be read");
                H5Sselect_hyperslab(file_space.get(), H5S_SELECT_SET, offset,
                                    nullptr, count, nullptr);
                Id memory = checked(H5Screate_simple(1, count, nullptr),
                                    H5Sclose, "a dataspace could not be made");
                block.resize(static_cast<size_t>(stop - start));
                check(H5Dread(dataset.get(), H5T_NATIVE_INT64, memory.get(),
                              file_space.get(), H5P_DEFAULT, block.data()),
                      "Unable to read labels");
                mapped.resize(block.size());
                // Clipped, so a corrupt index does not stop the rewrite
                // half way.
                const auto last = static_cast<std::int64_t>(lut.size()) - 1;
                for (size_t i = 0; i < block.size(); ++i) {
                    mapped[i] = lut[static_cast<size_t>(
                        std::clamp<std::int64_t>(block[i], 0, last))];
                }
                check(H5Dwrite(dataset.get(), H5T_NATIVE_UINT16, memory.get(),
                               file_space.get(), H5P_DEFAULT, mapped.data()),
                      "Unable to write labels");
            }
        }
    }
    write_classes();
}

void H5DatasetWriter::Impl::flush() {
    if (buffered == 0) return;
    const auto b = static_cast<std::int64_t>(buffered);
    const std::int64_t end = n + b;
    {
        Id type = pixel_type(pixel_dtype);
        // The bytes are numpy's little-endian values: written as the file
        // type itself, nothing converted.
        const hid_t memory = pixel_dtype == "float32" ? H5T_NATIVE_FLOAT
                             : pixel_dtype == "float16" ? type.get()
                                                        : H5T_NATIVE_UINT8;
        write_rows(f(), "images", n, b, memory, images.data());
    }
    write_rows(f(), "labels", n, b, H5T_NATIVE_UINT16, labels.data());
    {
        Id boolean = bool_type();
        write_rows(f(), "gt", n, b, boolean.get(), gt.data());
    }
    write_rows(f(), "split", n, b, H5T_NATIVE_UINT8, split.data());
    for (const std::string& name : string_columns()) flush_text(name);
    for (const NumericGroup& group : numeric_groups()) flush_group(group);
    for (const std::string& name : foreign) {
        Id dataset = open_dataset(f(), name);
        Id type = checked(H5Dget_type(dataset.get()), H5Tclose,
                          "the dataset's type could not be read");
        dataset.reset();
        std::vector<unsigned char> zeros(H5Tget_size(type.get()) * buffered,
                                         0);
        write_rows(f(), name, n, b, type.get(), zeros.data());
    }
    n = end;
    images.clear();
    buffered = 0;
    labels.clear();
    gt.clear();
    split.clear();
    for (auto& [name, values] : texts) values.clear();
    confidence.clear();
    px_rad.clear();
    deg.clear();
    derived.clear();
    nodata.clear();
}

void H5DatasetWriter::Impl::flush_text(const std::string& name) {
    // Made the first time a value is not empty, sized to the rows already
    // written (which read back as ""); a run with nothing to say here
    // writes nothing.
    const std::vector<std::string>& values = texts[name];
    if (!has_text[name] &&
        std::any_of(values.begin(), values.end(),
                    [](const std::string& value) { return !value.empty(); })) {
        Id type = text_type();
        create_dataset(f(), name, type.get(), {static_cast<hsize_t>(n)}, true,
                       {static_cast<hsize_t>(kMetaChunk)});
        has_text[name] = true;
    }
    if (has_text[name]) write_text_rows(f(), name, n, values);
}

void H5DatasetWriter::Impl::flush_group(const NumericGroup& group) {
    // Made the first time a row has a value for the group's first column,
    // the rows before filled with "unset".
    if (!has_group[group.name]) {
        bool wanted = false;
        const std::string first = group.columns.front().name;
        if (first == "confidence") {
            wanted = std::any_of(confidence.begin(), confidence.end(),
                                 [](std::uint8_t v) { return v != 0; });
        } else if (first == "orientation_px_rad") {
            wanted = std::any_of(px_rad.begin(), px_rad.end(),
                                 [](double v) { return !std::isnan(v); });
        } else {
            wanted = std::any_of(nodata.begin(), nodata.end(),
                                 [](std::uint32_t v) { return v != 0; });
        }
        if (!wanted) return;
        has_group[group.name] = true;
    }
    const auto b = static_cast<std::int64_t>(buffered);
    const std::vector<hsize_t> meta = {static_cast<hsize_t>(kMetaChunk)};
    const std::vector<hsize_t> before = {static_cast<hsize_t>(n)};
    for (const NumericColumn& column : group.columns) {
        const std::string name = column.name;
        const std::string dtype = column.dtype;
        if (dtype == "uint8") {
            if (!exists(f(), name)) {
                const std::uint8_t fill = 0;
                create_dataset(f(), name, H5T_NATIVE_UINT8, before, true,
                               meta, {}, &fill);
            }
            write_rows(f(), name, n, b, H5T_NATIVE_UINT8, confidence.data());
        } else if (dtype == "float32") {
            if (!exists(f(), name)) {
                const float fill = std::numeric_limits<float>::quiet_NaN();
                create_dataset(f(), name, H5T_NATIVE_FLOAT, before, true, meta,
                               {}, &fill);
            }
            const std::vector<double>& source =
                name == "orientation_px_rad" ? px_rad : deg;
            std::vector<float> values(source.size());
            for (size_t i = 0; i < source.size(); ++i) {
                values[i] = static_cast<float>(source[i]);
            }
            write_rows(f(), name, n, b, H5T_NATIVE_FLOAT, values.data());
        } else if (dtype == "bool") {
            Id boolean = bool_type();
            if (!exists(f(), name)) {
                const std::int8_t fill = 0;
                create_dataset(f(), name, boolean.get(), before, true, meta, {},
                               &fill);
            }
            write_rows(f(), name, n, b, boolean.get(), derived.data());
        } else {
            if (!exists(f(), name)) {
                const std::uint32_t fill = 0;
                create_dataset(f(), name, H5T_NATIVE_UINT32, before, true,
                               meta, {}, &fill);
            }
            write_rows(f(), name, n, b, H5T_NATIVE_UINT32, nodata.data());
        }
    }
}

void H5DatasetWriter::Impl::ensure_mask_datasets() {
    // Made on first use: legacy files gain them, mask-free exports stay
    // without.
    if (exists(f(), "mask_pixels")) return;
    const auto h = static_cast<hsize_t>(height);
    const auto w = static_cast<hsize_t>(width);
    create_dataset(f(), "mask_pixels", H5T_NATIVE_UINT8, {0, h, w}, true,
                   {static_cast<hsize_t>(chunk), h, w}, compression);
    const std::vector<hsize_t> meta = {static_cast<hsize_t>(kMetaChunk)};
    create_dataset(f(), "mask_sample", H5T_NATIVE_INT64, {0}, true, meta);
    Id type = text_type();
    create_dataset(f(), "mask_names", type.get(), {0}, true, meta);
}

void H5DatasetWriter::Impl::flush_masks() {
    if (mask_rows.empty()) return;
    ensure_mask_datasets();
    const auto count = static_cast<std::int64_t>(mask_rows.size());
    write_rows(f(), "mask_pixels", mask_n, count, H5T_NATIVE_UINT8,
               mask_pixels.data());
    write_rows(f(), "mask_sample", mask_n, count, H5T_NATIVE_INT64,
               mask_rows.data());
    write_text_rows(f(), "mask_names", mask_n, mask_names);
    mask_n += count;
    mask_pixels.clear();
    mask_rows.clear();
    mask_names.clear();
}

H5DatasetWriter::H5DatasetWriter(const std::string& path, int height,
                                 int width, int channels,
                                 std::vector<std::string> classes,
                                 const Storage& storage)
    : impl_(std::make_unique<Impl>()) {
    Lock lock;
    Impl& im = *impl_;
    im.height = height;
    im.width = width;
    im.channels = channels;
    im.classes = std::move(classes);
    im.pixel_dtype = storage.pixel_dtype;
    im.chunk = std::max(1, storage.chunk);
    im.compression = storage.compression;
    im.sample_bytes = static_cast<size_t>(height) * static_cast<size_t>(width) *
                      static_cast<size_t>(channels) *
                      pixel_itemsize(im.pixel_dtype);
    for (const std::string& name : string_columns()) im.texts[name];

    std::error_code failed;
    const auto native = from_utf8(path);
    const bool already = std::filesystem::exists(native, failed) &&
                         std::filesystem::file_size(native, failed) > 0;
    im.open(path);
    try {
        im.prepare(already, storage);
    } catch (...) {
        // Closed here, under the lock, rather than as the writer unwinds.
        im.file.reset();
        throw;
    }
}

void H5DatasetWriter::Impl::prepare(bool already, const Storage& storage) {
    Impl& im = *this;
    if (already && exists(im.f(), "images")) {
        im.validate_existing();
        im.n = rows_of(im.f(), "images");
        if (exists(im.f(), "mask_pixels")) {
            im.mask_n = rows_of(im.f(), "mask_pixels");
        }
    } else {
        im.create();
    }
    for (const std::string& name : string_columns()) {
        im.has_text[name] = exists(im.f(), name);
    }
    for (const NumericGroup& group : numeric_groups()) {
        bool any = false;
        for (const NumericColumn& column : group.columns) {
            any = any || exists(im.f(), column.name);
        }
        im.has_group[group.name] = any;
    }
    // The settings used last, so an append made with others becomes the
    // default next time.
    if (storage.overlap) {
        const double value = *storage.overlap;
        set_attribute(im.f(), "overlap", H5T_NATIVE_DOUBLE, 0, &value);
    }
    if (storage.split_negatives) {
        Id boolean = bool_type();
        const std::int8_t value = *storage.split_negatives ? 1 : 0;
        set_attribute(im.f(), "split_negatives", boolean.get(), 0, &value);
    }
    if (storage.negative_ratio) {
        const std::vector<double>& ratio = *storage.negative_ratio;
        // A list of none is still a list: an extent of 0, not a scalar.
        if (ratio.empty()) {
            const hsize_t dims[1] = {0};
            Id root = root_of(im.f());
            if (H5Aexists(root.get(), "negative_ratio") > 0) {
                H5Adelete(root.get(), "negative_ratio");
            }
            Id space(H5Screate_simple(1, dims, nullptr), H5Sclose);
            Id attribute(H5Acreate2(root.get(), "negative_ratio",
                                    H5T_NATIVE_DOUBLE, space.get(),
                                    H5P_DEFAULT, H5P_DEFAULT),
                         H5Aclose);
        } else {
            set_attribute(im.f(), "negative_ratio", H5T_NATIVE_DOUBLE,
                          ratio.size(), ratio.data());
        }
    }
    if (storage.positive_offset) {
        set_int_attribute(im.f(), "positive_offset", *storage.positive_offset);
    }
}

H5DatasetWriter::~H5DatasetWriter() {
    if (impl_ && impl_->file) {
        Lock lock;
        impl_->file.reset();
    }
}

size_t H5DatasetWriter::sample_bytes() const { return impl_->sample_bytes; }

std::int64_t H5DatasetWriter::add(const std::vector<std::uint8_t>& pixels,
                                  int label_index, bool gt, int split,
                                  const std::string& location,
                                  const std::string& object_id,
                                  int confidence,
                                  const H5Orientation* orientation,
                                  std::int64_t nodata_filled) {
    Impl& im = *impl_;
    if (pixels.size() != im.sample_bytes) {
        throw std::invalid_argument(
            "a sample's pixels are not the file's snippet size");
    }
    Lock lock;
    im.images.insert(im.images.end(), pixels.begin(), pixels.end());
    ++im.buffered;
    im.labels.push_back(static_cast<std::uint16_t>(label_index));
    im.gt.push_back(gt ? 1 : 0);
    im.split.push_back(static_cast<std::uint8_t>(split));
    im.texts["locations"].push_back(location);
    im.texts["object_ids"].push_back(object_id);
    im.confidence.push_back(static_cast<std::uint8_t>(
        confidence >= 1 && confidence <= 5 ? confidence : 0));
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const bool has_angle = orientation != nullptr && orientation->px_rad;
    im.px_rad.push_back(has_angle ? *orientation->px_rad : nan);
    im.deg.push_back(has_angle && orientation->deg ? *orientation->deg : nan);
    im.derived.push_back(has_angle && orientation->derived ? 1 : 0);
    im.nodata.push_back(static_cast<std::uint32_t>(
        std::max<std::int64_t>(0, nodata_filled)));
    const std::int64_t row =
        im.n + static_cast<std::int64_t>(im.buffered) - 1;
    if (im.buffered >= kFlushBatch ||
        im.images.size() >= kFlushBytes) {
        im.flush();
    }
    return row;
}

void H5DatasetWriter::add_mask(std::int64_t sample_row,
                               const std::string& name, const Bitmap& mask) {
    Impl& im = *impl_;
    if (mask.width != im.width || mask.height != im.height) {
        throw std::invalid_argument("a mask is not the file's snippet size");
    }
    Lock lock;
    im.mask_pixels.insert(im.mask_pixels.end(), mask.bits.begin(),
                          mask.bits.end());
    im.mask_rows.push_back(sample_row);
    im.mask_names.push_back(name);
    if (im.mask_rows.size() >= kFlushBatch ||
        im.mask_pixels.size() >= kFlushBytes) {
        im.flush_masks();
    }
}

std::int64_t H5DatasetWriter::close() {
    Impl& im = *impl_;
    Lock lock;
    try {
        im.flush();
        im.flush_masks();
    } catch (...) {
        im.file.reset();
        throw;
    }
    im.file.reset();
    return im.n;
}

const std::vector<std::string>& H5DatasetWriter::added_classes() const {
    return impl_->added;
}

const std::vector<std::string>& H5DatasetWriter::dropped_classes() const {
    return impl_->dropped;
}

}  // namespace geolabeller::raster
