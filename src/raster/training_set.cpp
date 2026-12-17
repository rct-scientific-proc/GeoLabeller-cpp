#include "raster/training_set.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <limits>
#include <numeric>
#include <system_error>
#include <utility>

#include <hdf5.h>

#include "core/numbers.h"
#include "core/paths.h"
#include "core/platform.h"
#include "core/python_random.h"
#include "core/python_text.h"
#include "raster/h5_library.h"
#include "raster/h5_writer.h"

namespace geolabeller::raster::trainingset {

namespace {

using h5::Id;
using h5::Lock;

// The one-per-row columns beside images, object_ids and features, in the
// order the Python app makes and writes them: name and numpy's dtype.
struct Column {
    const char* name;
    const char* dtype;
};
constexpr std::array<Column, 9> kRowColumns = {{{"labels", "uint16"},
                                                {"gt", "bool"},
                                                {"split", "uint8"},
                                                {"removed", "bool"},
                                                {"label_ids", "int64"},
                                                {"kinds", "uint8"},
                                                {"sources", "int32"},
                                                {"xs", "float64"},
                                                {"ys", "float64"}}};

// Label rows re-indexed at a time when a class is added.
constexpr std::int64_t kRelabelBlock = std::int64_t{1} << 20;

// -- failures ---------------------------------------------------------------------

[[noreturn]] void fail(const std::string& fallback) {
    throw TrainingSetFileError(h5::error_message(fallback));
}

void check(herr_t status, const std::string& what) {
    if (status < 0) fail(what);
}

Id checked(hid_t id, Id::Closer closer, const std::string& what) {
    if (id < 0) fail(what);
    return Id(id, closer);
}

// str(Path(path)): the system's separators.
std::string python_path_text(const std::string& path) {
    std::filesystem::path native = from_utf8(path);
    native.make_preferred();
    return to_utf8(native);
}

// -- types, as h5py makes them from numpy's ------------------------------------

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

// numpy's float16 as h5py describes it: a sign, 5 exponent bits (bias 15)
// and 10 mantissa bits, little-endian.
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

// The type a column is stored as, from numpy's name for it.
Id stored_type(const std::string& dtype) {
    if (dtype == "bool") return bool_type();
    if (dtype == "uint8") return copy_type(H5T_STD_U8LE);
    if (dtype == "uint16") return copy_type(H5T_STD_U16LE);
    if (dtype == "int32") return copy_type(H5T_STD_I32LE);
    if (dtype == "int64") return copy_type(H5T_STD_I64LE);
    if (dtype == "float64") return copy_type(H5T_IEEE_F64LE);
    if (dtype == "float16") return half_type();
    return text_type();
}

// A half's value: every half is a float exactly.
float half_value(std::uint16_t bits) {
    const std::uint32_t sign = static_cast<std::uint32_t>(bits & 0x8000u)
                               << 16;
    const std::uint32_t exponent = (bits >> 10) & 0x1fu;
    std::uint32_t mantissa = bits & 0x3ffu;
    std::uint32_t out = 0;
    if (exponent == 0) {
        if (mantissa == 0) {
            out = sign;
        } else {
            // Below the normal halves: made normal for the float.
            std::uint32_t shifts = 0;
            while ((mantissa & 0x400u) == 0) {
                mantissa <<= 1;
                ++shifts;
            }
            out = sign | ((113u - shifts) << 23) | ((mantissa & 0x3ffu) << 13);
        }
    } else if (exponent == 0x1fu) {
        out = sign | 0x7f800000u | (mantissa << 13);
    } else {
        out = sign | ((exponent + 112u) << 23) | (mantissa << 13);
    }
    return std::bit_cast<float>(out);
}

std::vector<std::uint16_t> halves_of(const std::vector<float>& values) {
    std::vector<std::uint16_t> out(values.size());
    std::transform(values.begin(), values.end(), out.begin(), half_bits);
    return out;
}

std::vector<float> floats_of(const std::vector<unsigned char>& bytes) {
    std::vector<float> out(bytes.size() / 2);
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = half_value(static_cast<std::uint16_t>(
            bytes[2 * i] | (static_cast<unsigned>(bytes[2 * i + 1]) << 8)));
    }
    return out;
}

// -- datasets ----------------------------------------------------------------------

bool exists(hid_t location, const std::string& name) {
    const htri_t found = H5Lexists(location, name.c_str(), H5P_DEFAULT);
    if (found < 0) H5Eclear2(H5E_DEFAULT);
    return found > 0;
}

Id open_dataset(hid_t file, const std::string& name) {
    return checked(H5Dopen2(file, name.c_str(), H5P_DEFAULT), H5Dclose,
                   "Unable to open object " + name);
}

std::vector<hsize_t> dims_of(hid_t dataset) {
    Id space = checked(H5Dget_space(dataset), H5Sclose,
                       "the dataset's extent could not be read");
    const int rank = H5Sget_simple_extent_ndims(space.get());
    std::vector<hsize_t> dims(static_cast<size_t>(std::max(rank, 0)));
    if (rank > 0) {
        H5Sget_simple_extent_dims(space.get(), dims.data(), nullptr);
    }
    return dims;
}

std::int64_t rows_of(hid_t dataset) {
    const std::vector<hsize_t> dims = dims_of(dataset);
    return dims.empty() ? 0 : static_cast<std::int64_t>(dims[0]);
}

// h5py's link creation: missing groups made on the way, the name ASCII.
Id link_plist() {
    Id plist = checked(H5Pcreate(H5P_LINK_CREATE), H5Pclose,
                       "a property list could not be made");
    H5Pset_create_intermediate_group(plist.get(), 1);
    H5Pset_char_encoding(plist.get(), H5T_CSET_ASCII);
    return plist;
}

// A dataset as h5py's create_dataset makes one: ``dims`` now, unlimited
// along the first axis when ``resizable``, chunked by ``chunks`` (none:
// contiguous), gzip at ``gzip_level`` (below 0: none), no fill value set
// and no times recorded (h5py's track_times=False).
Id create_dataset(hid_t file, const std::string& name, hid_t type,
                  const std::vector<hsize_t>& dims, bool resizable,
                  const std::vector<hsize_t>& chunks, int gzip_level = -1) {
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
    if (gzip_level >= 0) {
        check(H5Pset_deflate(dcpl.get(), static_cast<unsigned>(gzip_level)),
              "gzip could not be set");
    }
    H5Pset_obj_track_times(dcpl.get(), 0);
    H5Pset_attr_creation_order(dcpl.get(), 0);
    Id links = link_plist();
    return checked(H5Dcreate2(file, name.c_str(), type, space.get(),
                              links.get(), dcpl.get(), H5P_DEFAULT),
                   H5Dclose, "Unable to create dataset " + name);
}

// h5py's resize(rows, axis=0).
void set_rows(hid_t dataset, const std::string& name, std::int64_t rows) {
    std::vector<hsize_t> dims = dims_of(dataset);
    if (dims.empty() || rows < 0) fail("Unable to resize " + name);
    dims[0] = static_cast<hsize_t>(rows);
    check(H5Dset_extent(dataset, dims.data()), "Unable to resize " + name);
}

// Rows [start, start + count) of ``dataset``, every other axis whole: the
// file's selection and a memory space of that shape.
struct Selection {
    Id file;
    Id memory;
};

Selection select_rows(hid_t dataset, std::int64_t start, std::int64_t count) {
    Selection out;
    out.file = checked(H5Dget_space(dataset), H5Sclose,
                       "the dataset's extent could not be read");
    const int rank = H5Sget_simple_extent_ndims(out.file.get());
    std::vector<hsize_t> dims(static_cast<size_t>(std::max(rank, 1)), 0);
    H5Sget_simple_extent_dims(out.file.get(), dims.data(), nullptr);
    std::vector<hsize_t> offset(dims.size(), 0);
    std::vector<hsize_t> shape = dims;
    offset[0] = static_cast<hsize_t>(start);
    shape[0] = static_cast<hsize_t>(count);
    check(H5Sselect_hyperslab(out.file.get(), H5S_SELECT_SET, offset.data(),
                              nullptr, shape.data(), nullptr),
          "the rows could not be selected");
    out.memory = checked(H5Screate_simple(static_cast<int>(shape.size()),
                                          shape.data(), nullptr),
                         H5Sclose, "a dataspace could not be made");
    return out;
}

// h5py's resize(start + count) of ``name``, then rows start.. written from
// ``data`` (in ``memory_type``).
void write_rows(hid_t file, const std::string& name, std::int64_t start,
                std::int64_t count, hid_t memory_type, const void* data) {
    Id dataset = open_dataset(file, name);
    set_rows(dataset.get(), name, start + count);
    if (count <= 0) return;
    Selection rows = select_rows(dataset.get(), start, count);
    check(H5Dwrite(dataset.get(), memory_type, rows.memory.get(),
                   rows.file.get(), H5P_DEFAULT, data),
          "Unable to write " + name);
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

void read_rows(hid_t dataset, const std::string& name, std::int64_t start,
               std::int64_t count, hid_t memory_type, void* data) {
    if (count <= 0) return;
    Selection rows = select_rows(dataset, start, count);
    check(H5Dread(dataset, memory_type, rows.memory.get(), rows.file.get(),
                  H5P_DEFAULT, data),
          "Unable to read " + name);
}

// The first ``count`` rows of a column, as f[name][:count] reads them (no
// more than it holds), converted to T.
template <class T>
std::vector<T> read_column(hid_t file, const std::string& name,
                           std::int64_t count, hid_t memory_type) {
    Id dataset = open_dataset(file, name);
    const std::int64_t n =
        std::clamp<std::int64_t>(count, 0, rows_of(dataset.get()));
    std::vector<T> out(static_cast<size_t>(n));
    read_rows(dataset.get(), name, 0, n, memory_type, out.data());
    return out;
}

// A boolean column, as h5py's bool (or any whole number, nonzero true).
std::vector<bool> read_bools(hid_t file, const std::string& name,
                             std::int64_t count) {
    Id dataset = open_dataset(file, name);
    Id type = checked(H5Dget_type(dataset.get()), H5Tclose,
                      "the dataset's type could not be read");
    const bool is_enum = H5Tget_class(type.get()) == H5T_ENUM;
    dataset.reset();
    Id boolean = bool_type();
    const std::vector<std::uint8_t> raw = read_column<std::uint8_t>(
        file, name, count, is_enum ? boolean.get() : H5T_NATIVE_UINT8);
    std::vector<bool> out(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) out[i] = raw[i] != 0;
    return out;
}

// Text rows [start, start + count) as asstr() gives them: variable-length
// or fixed-length text (trailing NULs gone, as numpy's bytes lose them).
std::vector<std::string> read_text_rows(hid_t dataset, const std::string& name,
                                        std::int64_t start,
                                        std::int64_t count) {
    std::vector<std::string> out;
    if (count <= 0) return out;
    Id type = checked(H5Dget_type(dataset), H5Tclose,
                      "the dataset's type could not be read");
    if (H5Tget_class(type.get()) != H5T_STRING) {
        throw TrainingSetFileError(name + " does not hold text");
    }
    Selection rows = select_rows(dataset, start, count);
    if (H5Tis_variable_str(type.get()) > 0) {
        // Read in the file's own type (its character set kept: HDF5 does
        // not convert between them).
        std::vector<char*> pointers(static_cast<size_t>(count), nullptr);
        check(H5Dread(dataset, type.get(), rows.memory.get(), rows.file.get(),
                      H5P_DEFAULT, pointers.data()),
              "Unable to read " + name);
        for (char* value : pointers) out.emplace_back(value ? value : "");
        H5Treclaim(type.get(), rows.memory.get(), H5P_DEFAULT,
                   pointers.data());
        return out;
    }
    const size_t size = H5Tget_size(type.get());
    std::vector<char> raw(size * static_cast<size_t>(count));
    check(H5Dread(dataset, type.get(), rows.memory.get(), rows.file.get(),
                  H5P_DEFAULT, raw.data()),
          "Unable to read " + name);
    for (std::int64_t i = 0; i < count; ++i) {
        std::string value(raw.data() + static_cast<size_t>(i) * size, size);
        while (!value.empty() && value.back() == '\0') value.pop_back();
        out.push_back(value);
    }
    return out;
}

// f[name][:count] of a text column (count below 0: all of it).
std::vector<std::string> read_text(hid_t file, const std::string& name,
                                   std::int64_t count = -1) {
    Id dataset = open_dataset(file, name);
    const std::int64_t held = rows_of(dataset.get());
    const std::int64_t n = count < 0 ? held : std::min(count, held);
    return read_text_rows(dataset.get(), name, 0, n);
}

// Writes the 1-D column ``name``'s rows (unique, each within it) from
// ``data``, one value each, in ``memory_type``.
void write_points(hid_t file, const std::string& name,
                  const std::vector<hsize_t>& rows, hid_t memory_type,
                  const void* data) {
    Id dataset = open_dataset(file, name);
    if (rows.empty()) return;
    Id space = checked(H5Dget_space(dataset.get()), H5Sclose,
                       "the dataset's extent could not be read");
    check(H5Sselect_elements(space.get(), H5S_SELECT_SET, rows.size(),
                             rows.data()),
          "the rows could not be selected");
    const hsize_t count[1] = {rows.size()};
    Id memory = checked(H5Screate_simple(1, count, nullptr), H5Sclose,
                        "a dataspace could not be made");
    check(H5Dwrite(dataset.get(), memory_type, memory.get(), space.get(),
                   H5P_DEFAULT, data),
          "Unable to write " + name);
}

void write_classes(hid_t file, const std::vector<std::string>& classes) {
    Id type = text_type();
    // Contiguous and of fixed size: h5py's create_dataset(data=...).
    Id dataset = create_dataset(file, "classes", type.get(),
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

void flush(hid_t file) {
    check(H5Fflush(file, H5F_SCOPE_LOCAL), "Unable to flush file");
}

// -- attributes ----------------------------------------------------------------

Id root_of(hid_t file) {
    return checked(H5Gopen2(file, "/", H5P_DEFAULT), H5Gclose,
                   "the file's root could not be opened");
}

bool has_attribute(hid_t file, const char* name) {
    Id root = root_of(file);
    const htri_t found = H5Aexists(root.get(), name);
    if (found < 0) H5Eclear2(H5E_DEFAULT);
    return found > 0;
}

// Sets the file's attribute ``name`` to one value of ``type`` (written
// from ``data`` in ``memory_type``), an old one of that name gone.
void set_attribute(hid_t file, const char* name, hid_t type,
                   hid_t memory_type, const void* data) {
    Id root = root_of(file);
    if (H5Aexists(root.get(), name) > 0) {
        check(H5Adelete(root.get(), name), "Unable to delete attribute");
    }
    Id space = checked(H5Screate(H5S_SCALAR), H5Sclose,
                       "a dataspace could not be made");
    Id attribute = checked(H5Acreate2(root.get(), name, type, space.get(),
                                      H5P_DEFAULT, H5P_DEFAULT),
                           H5Aclose, "Unable to create attribute");
    check(H5Awrite(attribute.get(), memory_type, data),
          "Unable to write attribute");
}

// A Python int: numpy's int64.
void set_int(hid_t file, const char* name, std::int64_t value) {
    set_attribute(file, name, H5T_STD_I64LE, H5T_NATIVE_INT64, &value);
}

// A Python float: numpy's float64.
void set_float(hid_t file, const char* name, double value) {
    set_attribute(file, name, H5T_IEEE_F64LE, H5T_NATIVE_DOUBLE, &value);
}

// A Python str: h5py's variable-length UTF-8 text.
void set_text(hid_t file, const char* name, const std::string& value) {
    Id type = text_type();
    const char* pointer = value.c_str();
    set_attribute(file, name, type.get(), type.get(), &pointer);
}

// An attribute's one number (a scalar, or an array of one), as int() and
// float() take it: whole numbers and floats.
struct Number {
    bool whole = false;
    std::int64_t integer = 0;
    double value = 0.0;
};

Number number_attribute(hid_t file, const char* name) {
    Id root = root_of(file);
    Id attribute = checked(H5Aopen(root.get(), name, H5P_DEFAULT), H5Aclose,
                           std::string("Unable to open attribute ") + name);
    Id type = checked(H5Aget_type(attribute.get()), H5Tclose,
                      "the attribute's type could not be read");
    Id space = checked(H5Aget_space(attribute.get()), H5Sclose,
                       "the attribute's extent could not be read");
    if (H5Sget_simple_extent_npoints(space.get()) != 1) {
        throw TrainingSetError(std::string("attribute ") + name +
                               " is not one number");
    }
    Number out;
    switch (H5Tget_class(type.get())) {
        case H5T_INTEGER:
            check(H5Aread(attribute.get(), H5T_NATIVE_INT64, &out.integer),
                  "Unable to read attribute");
            out.whole = true;
            out.value = static_cast<double>(out.integer);
            return out;
        case H5T_FLOAT:
            check(H5Aread(attribute.get(), H5T_NATIVE_DOUBLE, &out.value),
                  "Unable to read attribute");
            return out;
        default:
            throw TrainingSetError(std::string("attribute ") + name +
                                   " is not a number");
    }
}

// int(f.attrs[name]): a float cut toward zero.
std::int64_t int_attribute(hid_t file, const char* name) {
    const Number number = number_attribute(file, name);
    if (number.whole) return number.integer;
    if (!std::isfinite(number.value)) {
        throw TrainingSetError(std::string("attribute ") + name +
                               " is not a whole number");
    }
    return static_cast<std::int64_t>(number.value);
}

double float_attribute(hid_t file, const char* name) {
    return number_attribute(file, name).value;
}

// time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
std::string utc_now() {
    const std::time_t now = std::time(nullptr);
    const std::tm parts = utc_calendar(now);
    char text[32] = {};
    std::strftime(text, sizeof text, "%Y-%m-%dT%H:%M:%SZ", &parts);
    return text;
}

// numpy's Generator.integers(0, n) for 1 <= n <= 2**32: Lemire's
// multiply-and-reject on 32 bits, no draw at all for n of 1.
std::uint64_t integers_below(NumpyGenerator& rng, std::uint64_t n) {
    if (n == 0 || n - 1 > 0xffffffffULL) {
        throw std::invalid_argument("integers_below: n out of range");
    }
    const std::uint64_t range = n - 1;
    if (range == 0) return 0;
    if (range == 0xffffffffULL) return rng.next_u32();
    const auto excluded = static_cast<std::uint32_t>(range + 1);
    std::uint64_t m = static_cast<std::uint64_t>(rng.next_u32()) * excluded;
    auto leftover = static_cast<std::uint32_t>(m);
    if (leftover < excluded) {
        const std::uint32_t threshold =
            (std::numeric_limits<std::uint32_t>::max() -
             static_cast<std::uint32_t>(range)) %
            excluded;
        while (leftover < threshold) {
            m = static_cast<std::uint64_t>(rng.next_u32()) * excluded;
            leftover = static_cast<std::uint32_t>(m);
        }
    }
    return m >> 32;
}

// What makes a file marked as a training set unusable, in the Python app's
// words (trainingset._damage), or nothing: an attribute or dataset
// missing; a dataset short of the rows its count says are in (more is an
// update cut short); classes not ending with hard_negative, once (MIC's
// rule, which ensure_classes and the hard negatives' index rely on).
std::optional<std::string> damage(hid_t h) {
    const std::array<const char*, 5> attributes = {
        "metres", "pixels", "rows", "looks", "sources_count"};
    struct Counted {
        const char* count;
        std::vector<std::string> names;
    };
    std::vector<Counted> counted = {
        {"rows", {"images", "object_ids", "features"}},
        {"looks", {"look_rows", "look_features"}},
        {"sources_count", {"source_paths", "source_marks"}}};
    for (const Column& column : kRowColumns) {
        counted[0].names.push_back(column.name);
    }
    std::vector<std::string> missing;
    for (const char* name : attributes) {
        if (!has_attribute(h, name)) missing.push_back(name);
    }
    if (!exists(h, "classes")) missing.push_back("classes");
    for (const Counted& group : counted) {
        for (const std::string& name : group.names) {
            if (!exists(h, name)) missing.push_back(name);
        }
    }
    const auto listed = [](const std::vector<std::string>& names) {
        std::string out;
        for (const std::string& name : names) {
            out += (out.empty() ? "" : ", ") + name;
        }
        return out;
    };
    if (!missing.empty()) {
        return "it is damaged (it has no " + listed(missing) + ")";
    }
    std::vector<std::string> short_of;
    for (const Counted& group : counted) {
        const std::int64_t count = int_attribute(h, group.count);
        for (const std::string& name : group.names) {
            Id dataset = open_dataset(h, name);
            if (rows_of(dataset.get()) < count) short_of.push_back(name);
        }
    }
    if (!short_of.empty()) {
        return "it is damaged (rows missing from " + listed(short_of) + ")";
    }
    const std::vector<std::string> classes = read_text(h, "classes");
    if (classes.empty() || classes.back() != kHardNegative ||
        std::count(classes.begin(), classes.end(),
                   std::string(kHardNegative)) != 1) {
        return std::string("its classes do not end with ") + kHardNegative +
               ", as MIC's must";
    }
    return std::nullopt;
}

}  // namespace

// -- names ---------------------------------------------------------------------------

std::string kind_name(int kind) {
    switch (kind) {
        case kLabel: return "label";
        case kBackground: return "background";
        case kIgnored: return "ignored";
        case kMistake: return "mistake";
        default: return "";
    }
}

OtherSize::OtherSize(double metres, std::int64_t pixels)
    : TrainingSetError("it holds " + general(metres) + " m snippets at " +
                       std::to_string(pixels) + " px"),
      metres_(metres),
      pixels_(pixels) {}

std::string default_path(const std::string& project_path, double metres,
                         int pixels) {
    const std::filesystem::path path = from_utf8(project_path);
    const std::string name = to_utf8(path.stem()) + ".training-" +
                             general(metres) + "m-" + std::to_string(pixels) +
                             "px.h5";
    std::filesystem::path out = path.parent_path() / from_utf8(name);
    out.make_preferred();
    return to_utf8(out);
}

// -- the table -----------------------------------------------------------------------

std::vector<std::string> Table::class_names() const {
    std::vector<std::string> out;
    out.reserve(labels.size());
    for (const std::uint16_t label : labels) out.push_back(classes.at(label));
    return out;
}

std::vector<bool> Table::active() const {
    std::vector<bool> out(removed.size());
    for (size_t i = 0; i < removed.size(); ++i) out[i] = !removed[i];
    return out;
}

// -- the file ------------------------------------------------------------------------

struct TrainingSet::Impl {
    std::string path;
    Id file;
    double metres = 0.0;
    int pixels = 0;

    hid_t f() const {
        if (!file) throw std::logic_error("the training set is closed");
        return file.get();
    }

    void create(double square, int size);
    void check_file(std::optional<double> square, int size);
    void drop_uncommitted();
    std::int64_t rows() const { return int_attribute(f(), "rows"); }
    std::vector<std::string> classes() const { return read_text(f(), "classes"); }
    // The rows of ``name`` (any order, again and again), each its whole
    // block of the other axes in ``memory_type`` (``item`` bytes a value),
    // read in runs of consecutive rows.
    std::vector<unsigned char> read_selected(
        const std::string& name, const std::vector<std::int64_t>& rows,
        hid_t memory_type, size_t item) const;
};

void TrainingSet::Impl::create(double square, int size) {
    const hid_t h = f();
    const auto p = static_cast<hsize_t>(size);
    const auto meta = static_cast<hsize_t>(kMetaChunk);
    {
        Id type = copy_type(H5T_STD_U8LE);
        create_dataset(h, "images", type.get(), {0, p, p, 3}, true,
                       {1, p, p, 3}, kImageGzip);
    }
    for (const Column& column : kRowColumns) {
        Id type = stored_type(column.dtype);
        create_dataset(h, column.name, type.get(), {0}, true, {meta});
    }
    {
        Id type = text_type();
        create_dataset(h, "object_ids", type.get(), {0}, true, {meta});
    }
    const auto features = static_cast<hsize_t>(kFeatures);
    const auto views = static_cast<hsize_t>(kViews);
    {
        Id type = half_type();
        create_dataset(h, "features", type.get(), {0, features}, true,
                       {static_cast<hsize_t>(kFeatureChunk), features});
    }
    for (const char* name : {"source_paths", "source_marks"}) {
        Id type = text_type();
        create_dataset(h, name, type.get(), {0}, true,
                       {static_cast<hsize_t>(kSourceChunk)});
    }
    {
        Id type = copy_type(H5T_STD_I64LE);
        create_dataset(h, "look_rows", type.get(), {0}, true, {meta});
    }
    {
        Id type = half_type();
        create_dataset(h, "look_features", type.get(), {0, views, features},
                       true,
                       {static_cast<hsize_t>(kLookChunk), views, features});
    }
    write_classes(h, {kHardNegative});
    set_int(h, kMark, kFormat);
    set_float(h, "metres", square);
    set_int(h, "pixels", size);
    set_int(h, "height", size);
    set_int(h, "width", size);
    set_int(h, "channels", 3);
    set_text(h, "trunk", kNetwork);
    set_int(h, "rows", 0);
    set_int(h, "looks", 0);
    set_int(h, "sources_count", 0);
    set_text(h, "created", utc_now());
}

void TrainingSet::Impl::check_file(std::optional<double> square, int size) {
    const hid_t h = f();
    if (!has_attribute(h, kMark)) {
        throw NotATrainingSet(
            std::string("it is not a Find Objects training set") +
            (exists(h, "images")
                 ? " (it looks like an HDF5 export: GeoLabeller adds to an "
                   "export only through Export)"
                 : ""));
    }
    if (int_attribute(h, kMark) > kFormat) {
        throw NotATrainingSet("a newer GeoLabeller wrote it");
    }
    if (const std::optional<std::string> damaged = damage(h)) {
        throw NotATrainingSet(*damaged);
    }
    const double held_metres = float_attribute(h, "metres");
    const std::int64_t held_pixels = int_attribute(h, "pixels");
    if (square && (std::abs(held_metres - *square) > 1e-6 ||
                   held_pixels != static_cast<std::int64_t>(size))) {
        throw OtherSize(held_metres, held_pixels);
    }
}

void TrainingSet::Impl::drop_uncommitted() {
    // Rows past the committed count are an update cut short.
    const hid_t h = f();
    const std::int64_t row_count = int_attribute(h, "rows");
    const std::int64_t look_count = int_attribute(h, "looks");
    const std::int64_t source_count = int_attribute(h, "sources_count");
    std::vector<std::string> per_row = {"images", "object_ids", "features"};
    for (const Column& column : kRowColumns) per_row.push_back(column.name);
    const auto trim = [&](const std::string& name, std::int64_t count) {
        Id dataset = open_dataset(h, name);
        if (rows_of(dataset.get()) != count) {
            set_rows(dataset.get(), name, count);
        }
    };
    for (const std::string& name : per_row) trim(name, row_count);
    for (const char* name : {"look_rows", "look_features"}) {
        trim(name, look_count);
    }
    for (const char* name : {"source_paths", "source_marks"}) {
        trim(name, source_count);
    }
}

std::vector<unsigned char> TrainingSet::Impl::read_selected(
    const std::string& name, const std::vector<std::int64_t>& rows,
    hid_t memory_type, size_t item) const {
    Id dataset = open_dataset(f(), name);
    const std::vector<hsize_t> dims = dims_of(dataset.get());
    size_t per_row = 1;
    for (size_t axis = 1; axis < dims.size(); ++axis) {
        per_row *= static_cast<size_t>(dims[axis]);
    }
    const size_t row_bytes = per_row * item;
    std::vector<unsigned char> out(rows.size() * row_bytes);
    if (rows.empty()) return out;
    const auto held = static_cast<std::int64_t>(dims.empty() ? 0 : dims[0]);
    for (const std::int64_t row : rows) {
        if (row < 0 || row >= held) {
            throw std::out_of_range("row " + std::to_string(row) +
                                    " is not in " + name + " (" +
                                    std::to_string(held) + " rows)");
        }
    }
    std::vector<std::int64_t> unique = rows;
    std::sort(unique.begin(), unique.end());
    unique.erase(std::unique(unique.begin(), unique.end()), unique.end());
    // Read in runs of consecutive rows: a chunked dataset read row by row
    // is slow.
    std::vector<unsigned char> block(unique.size() * row_bytes);
    size_t start = 0;
    while (start < unique.size()) {
        size_t end = start + 1;
        while (end < unique.size() && unique[end] == unique[end - 1] + 1) {
            ++end;
        }
        read_rows(dataset.get(), name, unique[start],
                  static_cast<std::int64_t>(end - start), memory_type,
                  block.data() + start * row_bytes);
        start = end;
    }
    for (size_t k = 0; k < rows.size(); ++k) {
        const auto at = static_cast<size_t>(
            std::lower_bound(unique.begin(), unique.end(), rows[k]) -
            unique.begin());
        std::memcpy(out.data() + k * row_bytes, block.data() + at * row_bytes,
                    row_bytes);
    }
    return out;
}

TrainingSet::TrainingSet(const std::string& path, std::optional<double> metres,
                         int pixels, bool create)
    : impl_(std::make_unique<Impl>()) {
    impl_->path = path;
    const std::filesystem::path native = from_utf8(path);
    std::error_code failed;
    const bool folder = std::filesystem::is_directory(native, failed);
    bool there = false;
    if (!folder && std::filesystem::exists(native, failed)) {
        const auto size = std::filesystem::file_size(native, failed);
        there = !failed && size > 0;
    }
    if (folder) throw NotATrainingSet("it is a folder");
    if (!there && !create) throw TrainingSetMissing(python_path_text(path));
    if (!there && !metres) {
        throw std::invalid_argument(
            "a new training set needs its square and its snippet size");
    }
    Lock lock;
    try {
        Id fapl = checked(H5Pcreate(H5P_FILE_ACCESS), H5Pclose,
                          "a property list could not be made");
        H5Pset_libver_bounds(fapl.get(), H5F_LIBVER_EARLIEST,
                             H5F_LIBVER_LATEST);
        if (there) {
            impl_->file = Id(H5Fopen(path.c_str(), H5F_ACC_RDWR, fapl.get()),
                             H5Fclose);
            if (!impl_->file) fail("Unable to open file");
            impl_->check_file(metres, pixels);
            impl_->drop_uncommitted();
        } else {
            impl_->file = Id(H5Fcreate(path.c_str(), H5F_ACC_TRUNC,
                                       H5P_DEFAULT, fapl.get()),
                             H5Fclose);
            if (!impl_->file) fail("Unable to create file");
            impl_->create(*metres, pixels);
        }
        impl_->metres = float_attribute(impl_->f(), "metres");
        impl_->pixels = static_cast<int>(int_attribute(impl_->f(), "pixels"));
    } catch (...) {
        // Closed under the lock, before it goes; a file being made is not
        // left half made.
        impl_->file.reset();
        if (!there) {
            std::error_code ignored;
            std::filesystem::remove(native, ignored);
        }
        throw;
    }
}

TrainingSet::~TrainingSet() {
    if (impl_ && impl_->file) {
        Lock lock;
        impl_->file.reset();
    }
}

TrainingSet::TrainingSet(TrainingSet&& other) noexcept = default;

TrainingSet& TrainingSet::operator=(TrainingSet&& other) noexcept {
    if (this != &other) {
        close();
        impl_ = std::move(other.impl_);
    }
    return *this;
}

void TrainingSet::close() {
    if (impl_ && impl_->file) {
        Lock lock;
        impl_->file.reset();
    }
}

TrainingSet::Impl& TrainingSet::open() const {
    if (!impl_ || !impl_->file) {
        throw std::logic_error("the training set is closed");
    }
    return *impl_;
}

const std::string& TrainingSet::path() const {
    if (!impl_) throw std::logic_error("the training set is closed");
    return impl_->path;
}

double TrainingSet::metres() const { return open().metres; }

int TrainingSet::pixels() const { return open().pixels; }

std::int64_t TrainingSet::size() const {
    Lock lock;
    return open().rows();
}

std::vector<std::string> TrainingSet::classes() const {
    Lock lock;
    return open().classes();
}

Table TrainingSet::table() const {
    Lock lock;
    const Impl& self = open();
    const hid_t h = self.f();
    const std::int64_t n = self.rows();
    Table out;
    out.classes = self.classes();
    out.labels = read_column<std::uint16_t>(h, "labels", n, H5T_NATIVE_UINT16);
    out.gt = read_bools(h, "gt", n);
    out.split = read_column<std::uint8_t>(h, "split", n, H5T_NATIVE_UINT8);
    out.removed = read_bools(h, "removed", n);
    out.label_ids =
        read_column<std::int64_t>(h, "label_ids", n, H5T_NATIVE_INT64);
    out.kinds = read_column<std::uint8_t>(h, "kinds", n, H5T_NATIVE_UINT8);
    out.sources = read_column<std::int32_t>(h, "sources", n, H5T_NATIVE_INT32);
    out.xs = read_column<double>(h, "xs", n, H5T_NATIVE_DOUBLE);
    out.ys = read_column<double>(h, "ys", n, H5T_NATIVE_DOUBLE);
    out.object_ids = read_text(h, "object_ids", n);
    out.source_paths = read_text(h, "source_paths");
    out.source_marks = read_text(h, "source_marks");
    out.looked = read_column<std::int64_t>(
        h, "look_rows", int_attribute(h, "looks"), H5T_NATIVE_INT64);
    return out;
}

std::vector<float> TrainingSet::features(
    const std::vector<std::int64_t>& rows) const {
    Lock lock;
    const Impl& self = open();
    Id half = half_type();
    return floats_of(self.read_selected("features", rows, half.get(), 2));
}

std::vector<std::uint8_t> TrainingSet::images(
    const std::vector<std::int64_t>& rows) const {
    Lock lock;
    const Impl& self = open();
    const std::vector<unsigned char> bytes =
        self.read_selected("images", rows, H5T_NATIVE_UINT8, 1);
    return std::vector<std::uint8_t>(bytes.begin(), bytes.end());
}

std::map<std::int64_t, std::vector<float>> TrainingSet::looks(
    const std::vector<std::int64_t>& rows) const {
    Lock lock;
    const Impl& self = open();
    const hid_t h = self.f();
    const std::vector<std::int64_t> held = read_column<std::int64_t>(
        h, "look_rows", int_attribute(h, "looks"), H5T_NATIVE_INT64);
    // A row looked at twice: its latest look.
    std::map<std::int64_t, std::int64_t> where;
    for (size_t i = 0; i < held.size(); ++i) {
        where[held[i]] = static_cast<std::int64_t>(i);
    }
    std::vector<std::int64_t> wanted;
    std::vector<std::int64_t> indices;
    for (const std::int64_t row : rows) {
        const auto found = where.find(row);
        if (found == where.end()) continue;
        wanted.push_back(row);
        indices.push_back(found->second);
    }
    std::map<std::int64_t, std::vector<float>> out;
    if (wanted.empty()) return out;
    Id half = half_type();
    const std::vector<float> values =
        floats_of(self.read_selected("look_features", indices, half.get(), 2));
    const size_t each = static_cast<size_t>(kViews) * kFeatures;
    for (size_t k = 0; k < wanted.size(); ++k) {
        out[wanted[k]] =
            std::vector<float>(values.begin() + static_cast<std::ptrdiff_t>(k * each),
                               values.begin() + static_cast<std::ptrdiff_t>((k + 1) * each));
    }
    return out;
}

std::vector<std::string> TrainingSet::ensure_classes(
    const std::vector<std::string>& names) {
    Lock lock;
    const Impl& self = open();
    const hid_t h = self.f();
    std::vector<std::string> classes = self.classes();
    std::vector<std::string> added;
    for (const std::string& name : names) {
        if (name.empty() || name == kHardNegative) continue;
        if (std::find(classes.begin(), classes.end(), name) != classes.end()) {
            continue;
        }
        if (std::find(added.begin(), added.end(), name) != added.end()) {
            continue;
        }
        added.push_back(name);
    }
    if (added.empty()) return classes;
    const auto old_at = std::find(classes.begin(), classes.end(),
                                  std::string(kHardNegative));
    if (old_at == classes.end()) {
        throw TrainingSetError("'hard_negative' is not in list");
    }
    const auto old_hn = static_cast<std::uint16_t>(old_at - classes.begin());
    std::vector<std::string> out;
    for (const std::string& name : classes) {
        if (name != kHardNegative) out.push_back(name);
    }
    out.insert(out.end(), added.begin(), added.end());
    out.push_back(kHardNegative);
    const auto new_hn = static_cast<std::uint16_t>(out.size() - 1);
    // The hard negatives' rows follow their class to its new place.
    const std::int64_t n = self.rows();
    {
        Id labels = open_dataset(h, "labels");
        const std::int64_t held = rows_of(labels.get());
        for (std::int64_t start = 0; start < n; start += kRelabelBlock) {
            const std::int64_t count =
                std::min({n, start + kRelabelBlock, held}) - start;
            if (count <= 0) break;
            std::vector<std::uint16_t> block(static_cast<size_t>(count));
            read_rows(labels.get(), "labels", start, count, H5T_NATIVE_UINT16,
                      block.data());
            for (std::uint16_t& label : block) {
                if (label == old_hn) label = new_hn;
            }
            Selection rows = select_rows(labels.get(), start, count);
            check(H5Dwrite(labels.get(), H5T_NATIVE_UINT16, rows.memory.get(),
                           rows.file.get(), H5P_DEFAULT, block.data()),
                  "Unable to write labels");
        }
    }
    check(H5Ldelete(h, "classes", H5P_DEFAULT), "Unable to delete classes");
    write_classes(h, out);
    return out;
}

std::int64_t TrainingSet::source_index(const std::string& path,
                                       const std::string& mark) {
    Lock lock;
    const Impl& self = open();
    const hid_t h = self.f();
    const std::int64_t count = int_attribute(h, "sources_count");
    const std::vector<std::string> paths = read_text(h, "source_paths", count);
    const std::vector<std::string> marks = read_text(h, "source_marks", count);
    const auto held = static_cast<std::int64_t>(
        std::min(paths.size(), marks.size()));
    for (std::int64_t i = held - 1; i >= 0; --i) {
        if (paths[static_cast<size_t>(i)] == path &&
            marks[static_cast<size_t>(i)] == mark) {
            return i;
        }
    }
    write_text_rows(h, "source_paths", count, {path});
    write_text_rows(h, "source_marks", count, {mark});
    set_int(h, "sources_count", count + 1);
    return count;
}

namespace {

// np.array(values, dtype) of Python ints: numpy refuses one its type
// cannot hold.
template <class T>
T narrowed(std::int64_t value, const char* dtype) {
    if (value < static_cast<std::int64_t>(std::numeric_limits<T>::min()) ||
        value > static_cast<std::int64_t>(std::numeric_limits<T>::max())) {
        throw TrainingSetError("Python integer " + std::to_string(value) +
                               " out of bounds for " + dtype);
    }
    return static_cast<T>(value);
}

}  // namespace

RowRange TrainingSet::append(const std::vector<NewRow>& rows,
                             const std::vector<std::uint8_t>& images,
                             const std::vector<float>& features,
                             const std::map<std::string, std::string>& marks) {
    Lock lock;
    Impl& self = open();
    const hid_t h = self.f();
    if (rows.empty()) {
        const std::int64_t n = self.rows();
        return {n, n};
    }
    // Rows that do not fit are refused before anything is written, in the
    // Python app's words (trainingset._refuse).
    for (const NewRow& row : rows) {
        const std::string kind = kind_name(row.kind);
        if (kind.empty()) {
            throw std::invalid_argument("a row of no known kind (" +
                                        std::to_string(row.kind) + ")");
        }
        if (row.split < kTrain || row.split > kTest) {
            throw std::invalid_argument("a row of no known split (" +
                                        std::to_string(row.split) + ")");
        }
        if (row.class_name.empty()) {
            throw std::invalid_argument("a row without a class");
        }
        if ((row.kind == kLabel) == (row.class_name == kHardNegative)) {
            throw std::invalid_argument(
                python_repr(row.class_name) + " is not a class for " + kind +
                " rows: labels have their own classes, every other row is "
                "a " + kHardNegative);
        }
    }
    const size_t k = rows.size();
    const auto p = static_cast<size_t>(self.pixels);
    if (images.size() != k * p * p * 3) {
        throw std::invalid_argument("append: the snippets are not " +
                                    std::to_string(k) + " of " +
                                    std::to_string(p) + " x " +
                                    std::to_string(p) + " x 3");
    }
    if (features.size() != k * kFeatures) {
        throw std::invalid_argument("append: the descriptions are not " +
                                    std::to_string(k) + " of " +
                                    std::to_string(kFeatures));
    }
    std::vector<std::string> names;
    names.reserve(k);
    for (const NewRow& row : rows) names.push_back(row.class_name);
    const std::vector<std::string> classes = ensure_classes(names);
    std::map<std::string, std::int64_t> index;
    for (size_t i = 0; i < classes.size(); ++i) {
        index[classes[i]] = static_cast<std::int64_t>(i);
    }
    // Each path once, in the order the rows name them.
    std::map<std::string, std::int64_t> sources;
    for (const NewRow& row : rows) {
        if (sources.count(row.path)) continue;
        const auto marked = marks.find(row.path);
        sources[row.path] = source_index(
            row.path, marked == marks.end() ? std::string() : marked->second);
    }
    const std::int64_t n = self.rows();
    // Every column made before any is written.
    std::vector<std::uint16_t> labels;
    std::vector<std::int8_t> gt;
    std::vector<std::uint8_t> split;
    std::vector<std::int8_t> removed(k, 0);
    std::vector<std::int64_t> label_ids;
    std::vector<std::uint8_t> kinds;
    std::vector<std::int32_t> source_column;
    std::vector<double> xs;
    std::vector<double> ys;
    std::vector<std::string> object_ids;
    for (const NewRow& row : rows) {
        const auto known = index.find(row.class_name);
        if (known == index.end()) {
            throw TrainingSetError(python_repr(row.class_name));
        }
        labels.push_back(narrowed<std::uint16_t>(known->second, "uint16"));
        gt.push_back(static_cast<std::int8_t>(row.kind == kLabel ? 1 : 0));
        split.push_back(narrowed<std::uint8_t>(row.split, "uint8"));
        label_ids.push_back(row.label_id);
        kinds.push_back(narrowed<std::uint8_t>(row.kind, "uint8"));
        source_column.push_back(
            narrowed<std::int32_t>(sources.at(row.path), "int32"));
        xs.push_back(row.x);
        ys.push_back(row.y);
        object_ids.push_back(row.object_id);
    }
    const auto count = static_cast<std::int64_t>(k);
    Id boolean = bool_type();
    write_rows(h, "labels", n, count, H5T_NATIVE_UINT16, labels.data());
    write_rows(h, "gt", n, count, boolean.get(), gt.data());
    write_rows(h, "split", n, count, H5T_NATIVE_UINT8, split.data());
    write_rows(h, "removed", n, count, boolean.get(), removed.data());
    write_rows(h, "label_ids", n, count, H5T_NATIVE_INT64, label_ids.data());
    write_rows(h, "kinds", n, count, H5T_NATIVE_UINT8, kinds.data());
    write_rows(h, "sources", n, count, H5T_NATIVE_INT32, source_column.data());
    write_rows(h, "xs", n, count, H5T_NATIVE_DOUBLE, xs.data());
    write_rows(h, "ys", n, count, H5T_NATIVE_DOUBLE, ys.data());
    write_text_rows(h, "object_ids", n, object_ids);
    write_rows(h, "images", n, count, H5T_NATIVE_UINT8, images.data());
    {
        Id half = half_type();
        const std::vector<std::uint16_t> halves = halves_of(features);
        write_rows(h, "features", n, count, half.get(), halves.data());
    }
    // An image's rows are cut again when the network changes, so this
    // names the one the rows came from.
    set_text(h, "trunk", kNetwork);
    set_int(h, "rows", n + count);         // last: the rows are in
    flush(h);
    return {n, n + count};
}

void TrainingSet::add_looks(const std::vector<std::int64_t>& rows,
                            const std::vector<float>& looks) {
    Lock lock;
    const Impl& self = open();
    if (rows.empty()) return;
    const size_t each = static_cast<size_t>(kViews) * kFeatures;
    if (looks.size() != rows.size() * each) {
        throw std::invalid_argument("add_looks: the looks are not " +
                                    std::to_string(rows.size()) + " of " +
                                    std::to_string(kViews) + " x " +
                                    std::to_string(kFeatures));
    }
    const hid_t h = self.f();
    const std::int64_t n = int_attribute(h, "looks");
    const auto k = static_cast<std::int64_t>(rows.size());
    write_rows(h, "look_rows", n, k, H5T_NATIVE_INT64, rows.data());
    {
        Id half = half_type();
        const std::vector<std::uint16_t> halves = halves_of(looks);
        write_rows(h, "look_features", n, k, half.get(), halves.data());
    }
    set_int(h, "looks", n + k);
    flush(h);
}

void TrainingSet::set_removed(const std::vector<std::int64_t>& rows) {
    Lock lock;
    const Impl& self = open();
    std::vector<std::int64_t> unique = rows;
    std::sort(unique.begin(), unique.end());
    unique.erase(std::unique(unique.begin(), unique.end()), unique.end());
    if (unique.empty()) return;
    const hid_t h = self.f();
    std::int64_t held = 0;
    {
        Id dataset = open_dataset(h, "removed");
        held = rows_of(dataset.get());
    }
    std::vector<hsize_t> points;
    for (const std::int64_t row : unique) {
        if (row < 0 || row >= held) {
            throw std::out_of_range("row " + std::to_string(row) +
                                    " is not in removed (" +
                                    std::to_string(held) + " rows)");
        }
        points.push_back(static_cast<hsize_t>(row));
    }
    const std::vector<std::int8_t> yes(points.size(), 1);
    Id boolean = bool_type();
    write_points(h, "removed", points, boolean.get(), yes.data());
    flush(h);
}

void TrainingSet::set_splits(const std::vector<std::int64_t>& rows,
                             const std::vector<int>& values) {
    Lock lock;
    const Impl& self = open();
    const hid_t h = self.f();
    std::vector<std::pair<std::int64_t, int>> pairs;
    for (size_t i = 0; i < std::min(rows.size(), values.size()); ++i) {
        pairs.emplace_back(rows[i], values[i]);
    }
    // Written in order, so a row given two ends with the larger.
    std::sort(pairs.begin(), pairs.end());
    std::map<std::int64_t, std::uint8_t> last;
    for (const auto& [row, value] : pairs) {
        last[row] = narrowed<std::uint8_t>(value, "uint8");
    }
    std::int64_t held = 0;
    {
        Id dataset = open_dataset(h, "split");
        held = rows_of(dataset.get());
    }
    std::vector<hsize_t> points;
    std::vector<std::uint8_t> data;
    for (const auto& [row, value] : last) {
        if (row < 0 || row >= held) {
            throw std::out_of_range("row " + std::to_string(row) +
                                    " is not in split (" +
                                    std::to_string(held) + " rows)");
        }
        points.push_back(static_cast<hsize_t>(row));
        data.push_back(value);
    }
    write_points(h, "split", points, H5T_NATIVE_UINT8, data.data());
    flush(h);
}

// -- what a file holds -------------------------------------------------------------

std::optional<FileInfo> describe_file(const std::string& path) {
    const std::filesystem::path native = from_utf8(path);
    std::error_code failed;
    if (!std::filesystem::is_regular_file(native, failed)) return std::nullopt;
    const auto bytes = std::filesystem::file_size(native, failed);
    if (failed || bytes == 0) return std::nullopt;
    FileInfo info;
    std::vector<std::string> classes;
    std::vector<std::uint16_t> labels;
    std::vector<bool> removed;
    std::vector<std::uint8_t> kinds;
    std::vector<std::uint8_t> split;
    {
        Lock lock;
        Id file(H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
        if (!file) {
            H5Eclear2(H5E_DEFAULT);
            return std::nullopt;
        }
        try {
            const hid_t h = file.get();
            if (!has_attribute(h, kMark) || damage(h)) return std::nullopt;
            info.rows = int_attribute(h, "rows");
            info.metres = float_attribute(h, "metres");
            info.pixels = int_attribute(h, "pixels");
            classes = read_text(h, "classes");
            labels = read_column<std::uint16_t>(h, "labels", info.rows,
                                                H5T_NATIVE_UINT16);
            removed = read_bools(h, "removed", info.rows);
            kinds = read_column<std::uint8_t>(h, "kinds", info.rows,
                                              H5T_NATIVE_UINT8);
            split = read_column<std::uint8_t>(h, "split", info.rows,
                                              H5T_NATIVE_UINT8);
        } catch (const TrainingSetError&) {
            return std::nullopt;
        }
    }
    // damage() saw every column hold its rows and hard_negative last.
    const size_t n = labels.size();
    const size_t hn = classes.size() - 1;
    for (size_t c = 0; c < classes.size(); ++c) {
        if (c == hn) continue;
        std::int64_t count = 0;
        for (size_t i = 0; i < n; ++i) {
            if (labels[i] == c && !removed[i]) ++count;
        }
        info.labels.emplace_back(classes[c], count);
    }
    for (size_t i = 0; i < n; ++i) {
        if (removed[i]) continue;
        ++info.active;
        if (kinds[i] == kBackground) ++info.background;
        if (kinds[i] == kIgnored) ++info.ignored;
        if (kinds[i] == kMistake) ++info.mistakes;
        if (split[i] < 3) ++info.split[split[i]];
    }
    info.bytes = bytes;
    return info;
}

// -- splitting ---------------------------------------------------------------------

std::vector<int> assign_splits(const std::vector<std::string>& new_classes,
                               const std::vector<std::string>& new_objects,
                               const SplitCounts& existing_counts,
                               const ObjectSplits& object_splits,
                               const std::array<double, 3>& shares,
                               NumpyGenerator& rng) {
    if (new_objects.size() != new_classes.size()) {
        throw std::invalid_argument(
            "assign_splits: an object (or \"\") for every class");
    }
    // shares / shares.sum(): numpy adds three in order.
    const double total = (shares[0] + shares[1]) + shares[2];
    std::array<double, 3> share{};
    for (size_t s = 0; s < 3; ++s) share[s] = shares[s] / total;
    std::map<std::string, std::array<double, 3>> counts;
    for (const auto& [name, held] : existing_counts) {
        counts[name] = {static_cast<double>(held[0]),
                        static_cast<double>(held[1]),
                        static_cast<double>(held[2])};
    }
    std::map<std::string, std::int64_t> totals;
    for (const std::string& name : new_classes) ++totals[name];
    for (const auto& [name, extra] : totals) {
        counts.emplace(name, std::array<double, 3>{0.0, 0.0, 0.0});
    }
    std::map<std::string, double> final_count;
    for (const auto& [name, held] : counts) {
        const auto extra = totals.find(name);
        final_count[name] =
            (held[0] + held[1] + held[2]) +
            static_cast<double>(extra == totals.end() ? 0 : extra->second);
    }
    ObjectSplits objects = object_splits;
    // A new object's views, so all of them are counted when its split is
    // chosen (counted a view at a time, twenty 3-view objects of a class
    // went 57 / 0 / 3, not 42 / 9 / 9).
    std::map<std::string, std::vector<size_t>> views;
    for (size_t i = 0; i < new_objects.size(); ++i) {
        if (!new_objects[i].empty()) views[new_objects[i]].push_back(i);
    }
    std::vector<int> out(new_classes.size(), kTrain);
    std::vector<bool> done(new_classes.size(), false);
    std::vector<std::int64_t> order(new_classes.size());
    std::iota(order.begin(), order.end(), std::int64_t{0});
    rng.shuffle(order);                    // rng.permutation(n)
    for (const std::int64_t i : order) {
        if (done[static_cast<size_t>(i)]) continue;
        const std::string& name = new_classes[static_cast<size_t>(i)];
        const std::string& object = new_objects[static_cast<size_t>(i)];
        const std::array<double, 3>& count = counts.at(name);
        int choice = 0;
        const auto known = object.empty() ? objects.end() : objects.find(object);
        if (known != objects.end()) {
            choice = known->second;
        } else {
            const double wanted = final_count.at(name);
            std::array<double, 3> deficit{};
            for (size_t s = 0; s < 3; ++s) {
                deficit[s] = share[s] * wanted - count[s];
            }
            const double top = *std::max_element(deficit.begin(), deficit.end());
            // np.flatnonzero(np.isclose(deficit, top)): rtol 1e-5, atol 1e-8.
            std::vector<int> best;
            for (size_t s = 0; s < 3; ++s) {
                if (std::abs(deficit[s] - top) <= 1e-8 + 1e-5 * std::abs(top)) {
                    best.push_back(static_cast<int>(s));
                }
            }
            choice = best[static_cast<size_t>(integers_below(rng, best.size()))];
            if (!object.empty()) objects[object] = choice;
        }
        // The row, or every view of its object, each in its own class.
        const std::vector<size_t> alone{static_cast<size_t>(i)};
        for (const size_t k : object.empty() ? alone : views.at(object)) {
            counts.at(new_classes[k]).at(static_cast<size_t>(choice)) += 1.0;
            out[k] = choice;
            done[k] = true;
        }
    }
    return out;
}

SplitCounts split_counts(const Table& table) {
    SplitCounts out;
    const size_t n =
        std::min({table.labels.size(), table.split.size(), table.removed.size()});
    for (size_t i = 0; i < n; ++i) {
        if (table.removed[i]) continue;
        auto& counts = out[table.classes.at(table.labels[i])];
        counts.at(table.split[i]) += 1;
    }
    return out;
}

ObjectSplits object_splits(const Table& table) {
    ObjectSplits out;
    const size_t n = std::min({table.object_ids.size(), table.split.size(),
                               table.removed.size()});
    for (size_t i = 0; i < n; ++i) {
        const std::string& object = table.object_ids[i];
        if (object.empty() || table.removed[i]) continue;
        out.emplace(object, static_cast<int>(table.split[i]));
    }
    return out;
}

}  // namespace geolabeller::raster::trainingset
