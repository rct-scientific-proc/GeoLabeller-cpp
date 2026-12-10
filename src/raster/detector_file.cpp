#include "raster/detector_file.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <optional>
#include <system_error>
#include <vector>

#include <hdf5.h>

#include "core/identity.h"
#include "core/paths.h"
#include "core/python_json.h"
#include "core/python_text.h"
#include "core/version.h"
#include "raster/h5_library.h"

// Last: MoveFileExW, as os.replace calls it.
#include <windows.h>

namespace geolabeller::raster::detectorfile {

namespace {

using detection::DetectorModel;
using detection::HeadWeights;
using detection::kHeadHidden;
using detection::NamerWeights;
using h5::Id;
using h5::Lock;

// The file's layers, as format 3 names them, in the order Python reads
// them, beside PyTorch's state keys.
struct Layer {
    const char* name;
    const char* key;
};
constexpr std::array<Layer, 4> kLayers = {{{"layer1_weight", "0.weight"},
                                           {"layer1_bias", "0.bias"},
                                           {"layer2_weight", "3.weight"},
                                           {"layer2_bias", "3.bias"}}};

// -- failures ---------------------------------------------------------------------

[[noreturn]] void fail(const std::string& fallback) {
    throw DetectorFileError(h5::error_message(fallback));
}

void check(herr_t status, const std::string& what) {
    if (status < 0) fail(what);
}

Id checked(hid_t id, Id::Closer closer, const std::string& what) {
    if (id < 0) fail(what);
    return Id(id, closer);
}

// What a damaged file is refused with: f"a damaged detector file
// ({type(exc).__name__}: {exc})".
[[noreturn]] void damaged(const std::string& type, const std::string& text) {
    throw DetectorFileRefused("a damaged detector file (" + type + ": " + text + ")");
}

// h5py's KeyError for a name a file does not hold: str() of a KeyError is
// the repr of its message.
[[noreturn]] void missing(const std::string& message) {
    damaged("KeyError", python_repr(message));
}

// str(Path(path)): the system's separators.
std::string path_text(const std::string& path) {
    std::filesystem::path native = from_utf8(path);
    native.make_preferred();
    return to_utf8(native);
}

// -- writing ---------------------------------------------------------------------------

// h5py.string_dtype("utf-8"): variable-length, UTF-8.
Id text_type() {
    Id type = checked(H5Tcopy(H5T_C_S1), H5Tclose, "the text type could not be made");
    H5Tset_size(type.get(), H5T_VARIABLE);
    H5Tset_cset(type.get(), H5T_CSET_UTF8);
    return type;
}

void set_attribute(hid_t object, const char* name, hid_t type,
                   hid_t memory_type, const void* data) {
    Id space = checked(H5Screate(H5S_SCALAR), H5Sclose,
                       "a dataspace could not be made");
    Id attribute = checked(H5Acreate2(object, name, type, space.get(),
                                      H5P_DEFAULT, H5P_DEFAULT),
                           H5Aclose, "Unable to create attribute");
    check(H5Awrite(attribute.get(), memory_type, data),
          "Unable to write attribute");
}

// A Python str, int and float, as h5py stores them.
void set_text(hid_t object, const char* name, const std::string& value) {
    Id type = text_type();
    const char* pointer = value.c_str();
    set_attribute(object, name, type.get(), type.get(), &pointer);
}

void set_int(hid_t object, const char* name, std::int64_t value) {
    set_attribute(object, name, H5T_STD_I64LE, H5T_NATIVE_INT64, &value);
}

void set_float(hid_t object, const char* name, double value) {
    set_attribute(object, name, H5T_IEEE_F64LE, H5T_NATIVE_DOUBLE, &value);
}

// _json(value): json.dumps of it, one line, ASCII.
std::string json_text(const Json& value) { return dump_python(value, std::nullopt, true); }

// h5py's link creation: missing groups made on the way, the name ASCII.
Id link_plist() {
    Id plist = checked(H5Pcreate(H5P_LINK_CREATE), H5Pclose,
                       "a property list could not be made");
    H5Pset_create_intermediate_group(plist.get(), 1);
    H5Pset_char_encoding(plist.get(), H5T_CSET_ASCII);
    return plist;
}

// create_dataset(name, data=float32 array): contiguous, no filters, no
// times recorded.
void write_floats(hid_t group, const char* name, const std::vector<hsize_t>& dims,
                  const std::vector<float>& values) {
    Id space = checked(H5Screate_simple(static_cast<int>(dims.size()), dims.data(),
                                        nullptr),
                       H5Sclose, "a dataspace could not be made");
    Id dcpl = checked(H5Pcreate(H5P_DATASET_CREATE), H5Pclose,
                      "a property list could not be made");
    H5Pset_obj_track_times(dcpl.get(), 0);
    Id links = link_plist();
    Id dataset = checked(H5Dcreate2(group, name, H5T_IEEE_F32LE, space.get(),
                                    links.get(), dcpl.get(), H5P_DEFAULT),
                         H5Dclose, std::string("Unable to create dataset ") + name);
    if (!values.empty()) {
        check(H5Dwrite(dataset.get(), H5T_NATIVE_FLOAT, H5S_ALL, H5S_ALL,
                       H5P_DEFAULT, values.data()),
              std::string("Unable to write ") + name);
    }
}

// _write_head: the four layers, then mean and std.
void write_head(hid_t group, const HeadWeights& head) {
    const auto inputs = static_cast<hsize_t>(head.inputs);
    const auto outputs = static_cast<hsize_t>(head.outputs);
    const auto hidden = static_cast<hsize_t>(kHeadHidden);
    write_floats(group, "layer1_weight", {hidden, inputs}, head.layer1_weight);
    write_floats(group, "layer1_bias", {hidden}, head.layer1_bias);
    write_floats(group, "layer2_weight", {outputs, hidden}, head.layer2_weight);
    write_floats(group, "layer2_bias", {outputs}, head.layer2_bias);
    write_floats(group, "mean", {inputs}, head.mean);
    write_floats(group, "std", {inputs}, head.std);
}

Id create_group(hid_t file, const char* name) {
    Id links = link_plist();
    return checked(H5Gcreate2(file, name, links.get(), H5P_DEFAULT, H5P_DEFAULT),
                   H5Gclose, std::string("Unable to create group ") + name);
}

// model.settings or {}: what Python counts as false is an empty object.
Json object_or_empty(const Json& value) {
    return python_truthy(value) ? value : Json::object();
}

// -- reading ---------------------------------------------------------------------------

// An attribute's one value as h5py gives it back.
struct Value {
    enum class Kind { kText, kWhole, kReal, kOther } kind = Kind::kOther;
    std::string text;
    std::int64_t whole = 0;
    double real = 0.0;
};

// The attribute ``name`` of ``object``, or nullopt with h5py's KeyError
// message in ``why`` when there is none.
std::optional<Value> attribute(hid_t object, const char* name, std::string* why) {
    const hid_t opened = H5Aopen(object, name, H5P_DEFAULT);
    if (opened < 0) {
        const std::string message =
            h5::error_message(std::string("Unable to synchronously open attribute "
                                          "(can't locate attribute: '") +
                              name + "')");
        if (why != nullptr) *why = message;
        return std::nullopt;
    }
    Id attr(opened, H5Aclose);
    Id type = checked(H5Aget_type(attr.get()), H5Tclose,
                      "the attribute's type could not be read");
    Id space = checked(H5Aget_space(attr.get()), H5Sclose,
                       "the attribute's extent could not be read");
    Value out;
    if (H5Sget_simple_extent_npoints(space.get()) != 1) return out;
    switch (H5Tget_class(type.get())) {
        case H5T_STRING: {
            out.kind = Value::Kind::kText;
            if (H5Tis_variable_str(type.get()) > 0) {
                char* pointer = nullptr;
                check(H5Aread(attr.get(), type.get(), &pointer),
                      "Unable to read attribute");
                out.text = pointer != nullptr ? pointer : "";
                H5free_memory(pointer);
            } else {
                // numpy's bytes: trailing NULs gone.
                std::vector<char> raw(H5Tget_size(type.get()));
                check(H5Aread(attr.get(), type.get(), raw.data()),
                      "Unable to read attribute");
                out.text.assign(raw.begin(), raw.end());
                while (!out.text.empty() && out.text.back() == '\0') {
                    out.text.pop_back();
                }
            }
            return out;
        }
        case H5T_INTEGER:
            out.kind = Value::Kind::kWhole;
            check(H5Aread(attr.get(), H5T_NATIVE_INT64, &out.whole),
                  "Unable to read attribute");
            out.real = static_cast<double>(out.whole);
            return out;
        case H5T_FLOAT:
            out.kind = Value::Kind::kReal;
            check(H5Aread(attr.get(), H5T_NATIVE_DOUBLE, &out.real),
                  "Unable to read attribute");
            return out;
        default:
            return out;
    }
}

// attrs[name], or the damage its KeyError makes.
Value required(hid_t object, const char* name) {
    std::string why;
    std::optional<Value> value = attribute(object, name, &why);
    if (!value) missing(why);
    return *value;
}

// _text(value): text as it is, a number as str() spells it.
std::string text_of(const Value& value) {
    switch (value.kind) {
        case Value::Kind::kText: return value.text;
        case Value::Kind::kWhole: return std::to_string(value.whole);
        case Value::Kind::kReal: return python_float_repr(value.real);
        default: damaged("TypeError", "an attribute that is not one value");
    }
}

// The value as JSON, for python_float_of and python_int_of.
Json json_of(const Value& value) {
    switch (value.kind) {
        case Value::Kind::kText: return value.text;
        case Value::Kind::kWhole: return value.whole;
        case Value::Kind::kReal: return value.real;
        default: return nullptr;
    }
}

// float(attrs[name])
double real_of(const Value& value) {
    if (value.kind == Value::Kind::kWhole || value.kind == Value::Kind::kReal) {
        return value.real;
    }
    if (value.kind == Value::Kind::kText) {
        if (const std::optional<double> number = python_float(value.text)) {
            return *number;
        }
        damaged("ValueError",
                "could not convert string to float: " + python_repr(value.text));
    }
    damaged("TypeError", "float() argument must be a string or a real number");
}

// int(value): the number, or the exception Python raises (its type and
// words).
struct Whole {
    std::optional<std::int64_t> value;
    std::string type;
    std::string text;
};

Whole int_of(const Value& value) {
    if (value.kind == Value::Kind::kWhole) return {value.whole, "", ""};
    if (value.kind == Value::Kind::kReal) {
        if (std::isnan(value.real)) {
            return {std::nullopt, "ValueError", "cannot convert float NaN to integer"};
        }
        if (std::isinf(value.real)) {
            return {std::nullopt, "OverflowError",
                    "cannot convert float infinity to integer"};
        }
        // Past what a whole number here holds (Python's int() would take
        // it, and the file fail later): refused, not cast out of range.
        if (!(value.real > -9223372036854775808.0 && value.real < 9223372036854775808.0)) {
            return {std::nullopt, "OverflowError", "the number is too large for this file"};
        }
        return {static_cast<std::int64_t>(value.real), "", ""};
    }
    if (value.kind == Value::Kind::kText) {
        if (const std::optional<std::int64_t> number = python_int_of(value.text)) {
            return {*number, "", ""};
        }
        return {std::nullopt, "ValueError",
                "invalid literal for int() with base 10: " + python_repr(value.text)};
    }
    return {std::nullopt, "TypeError",
            "int() argument must be a string, a bytes-like object or a real "
            "number"};
}

// int(attrs[name]) inside the reading: a failure is damage.
std::int64_t whole_of(const Value& value) {
    const Whole whole = int_of(value);
    if (!whole.value) damaged(whole.type, whole.text);
    return *whole.value;
}

// json.loads(_text(attrs[name]))
Json json_attribute(hid_t object, const char* name) {
    const std::string text = text_of(required(object, name));
    try {
        return python_json_load(text);
    } catch (const PythonJsonError& failed) {
        const std::string what = failed.what();
        damaged(what.starts_with("Exceeds the limit") ? "ValueError" : "JSONDecodeError",
                what);
    }
}

// type(value).__name__ of a decoded JSON value.
std::string python_type(const Json& value) {
    if (value.is_null()) return "NoneType";
    if (value.is_boolean()) return "bool";
    if (value.is_number_integer() || value.is_number_unsigned()) return "int";
    if (value.is_number_float()) return "float";
    if (value.is_string()) return "str";
    if (value.is_array()) return "list";
    return "dict";
}

// [str(name) for name in json.loads(...)]: a list's items, a text's
// characters, an object's keys.
std::vector<std::string> names_of(const Json& value) {
    std::vector<std::string> out;
    if (value.is_array()) {
        for (const Json& item : value) out.push_back(python_str(item));
    } else if (value.is_string()) {
        for (const char32_t c : code_points(value.get_ref<const std::string&>())) {
            out.push_back(utf8(std::u32string(1, c)));
        }
    } else if (value.is_object()) {
        for (const auto& item : value.items()) out.push_back(item.key());
    } else {
        damaged("TypeError", "'" + python_type(value) + "' object is not iterable");
    }
    return out;
}

// dict(json.loads(...) or {}): an object as it is, nothing for what Python
// counts as false, a list of pairs made one.
Json dict_of(const Json& value) {
    if (!python_truthy(value)) return Json::object();
    if (value.is_object()) return value;
    if (value.is_array()) {
        Json out = Json::object();
        for (size_t i = 0; i < value.size(); ++i) {
            const Json& pair = value[i];
            if (!pair.is_array()) {
                damaged("TypeError", "cannot convert dictionary update sequence "
                                     "element #" + std::to_string(i) + " to a sequence");
            }
            if (pair.size() != 2) {
                damaged("ValueError", "dictionary update sequence element #" +
                                          std::to_string(i) + " has length " +
                                          std::to_string(pair.size()) +
                                          "; 2 is required");
            }
            if (pair[0].is_array() || pair[0].is_object()) {
                damaged("TypeError", "unhashable type: '" + python_type(pair[0]) + "'");
            }
            out[pair[0].is_string() ? pair[0].get<std::string>() : python_str(pair[0])] =
                pair[1];
        }
        return out;
    }
    if (value.is_string()) {
        damaged("ValueError", "dictionary update sequence element #0 has length 1; "
                              "2 is required");
    }
    damaged("TypeError", "'" + python_type(value) + "' object is not iterable");
}

bool has_link(hid_t location, const char* name) {
    const htri_t found = H5Lexists(location, name, H5P_DEFAULT);
    if (found < 0) H5Eclear2(H5E_DEFAULT);
    return found > 0;
}

// f[name], or the damage its KeyError makes.
Id open_object(hid_t location, const char* name) {
    const hid_t opened = H5Oopen(location, name, H5P_DEFAULT);
    if (opened < 0) {
        missing(h5::error_message(std::string("Unable to synchronously open object "
                                              "(object '") +
                                  name + "' doesn't exist)"));
    }
    return Id(opened, H5Oclose);
}

struct Array {
    std::vector<hsize_t> shape;
    std::vector<float> values;
};

// np.asarray(group[name], np.float32)
Array read_array(hid_t group, const char* name) {
    Id dataset = open_object(group, name);
    if (H5Iget_type(dataset.get()) != H5I_DATASET) {
        damaged("TypeError", std::string(name) + " is not a dataset");
    }
    Id space = checked(H5Dget_space(dataset.get()), H5Sclose,
                       "the dataset's extent could not be read");
    const int rank = H5Sget_simple_extent_ndims(space.get());
    Array out;
    out.shape.resize(static_cast<size_t>(std::max(rank, 0)));
    if (rank > 0) H5Sget_simple_extent_dims(space.get(), out.shape.data(), nullptr);
    size_t count = 1;
    for (const hsize_t d : out.shape) count *= static_cast<size_t>(d);
    out.values.resize(count);
    if (count > 0 &&
        H5Dread(dataset.get(), H5T_NATIVE_FLOAT, H5S_ALL, H5S_ALL, H5P_DEFAULT,
                out.values.data()) < 0) {
        damaged("ValueError", h5::error_message(std::string("could not read ") + name));
    }
    return out;
}

// tuple(shape) as Python writes it: (), (3,), (512, 1).
std::string python_shape(const std::vector<hsize_t>& shape) {
    std::string out = "(";
    for (size_t i = 0; i < shape.size(); ++i) {
        if (i > 0) out += ", ";
        out += std::to_string(shape[i]);
    }
    return out + (shape.size() == 1 ? ",)" : ")");
}

// torch.Size([256, 4])
std::string torch_size(const std::vector<hsize_t>& shape) {
    std::string out = "torch.Size([";
    for (size_t i = 0; i < shape.size(); ++i) {
        if (i > 0) out += ", ";
        out += std::to_string(shape[i]);
    }
    return out + "])";
}

// _read_head: the four layers (in kLayers' order), the outputs checked
// against the classes, the head made as make_head makes one (PyTorch's
// load_state_dict refusing a layer of another shape), then mean and std.
HeadWeights read_head(hid_t group, const std::string& group_name, int outputs) {
    std::array<Array, 4> layers;
    for (size_t i = 0; i < kLayers.size(); ++i) {
        layers[i] = read_array(group, kLayers[i].name);
    }
    if (layers[2].shape.empty()) damaged("IndexError", "tuple index out of range");
    if (static_cast<std::int64_t>(layers[2].shape[0]) != outputs) {
        damaged("ValueError", group_name + ": " + std::to_string(layers[2].shape[0]) +
                                  " outputs for " + std::to_string(outputs) + " classes");
    }
    if (layers[0].shape.size() < 2) damaged("IndexError", "tuple index out of range");
    const hsize_t inputs = layers[0].shape[1];
    const auto hidden = static_cast<hsize_t>(kHeadHidden);
    const auto out = static_cast<hsize_t>(outputs);
    const std::array<std::vector<hsize_t>, 4> wanted = {
        std::vector<hsize_t>{hidden, inputs}, std::vector<hsize_t>{hidden},
        std::vector<hsize_t>{out, hidden}, std::vector<hsize_t>{out}};
    std::string mismatches;
    for (size_t i = 0; i < kLayers.size(); ++i) {
        if (layers[i].shape == wanted[i]) continue;
        mismatches += std::string("\n\tsize mismatch for ") + kLayers[i].key +
                      ": copying a param with shape " + torch_size(layers[i].shape) +
                      " from checkpoint, the shape in current model is " +
                      torch_size(wanted[i]) + ".";
    }
    if (!mismatches.empty()) {
        damaged("RuntimeError",
                "Error(s) in loading state_dict for Sequential:" + mismatches);
    }
    HeadWeights head;
    head.inputs = static_cast<int>(inputs);
    head.outputs = outputs;
    head.layer1_weight = std::move(layers[0].values);
    head.layer1_bias = std::move(layers[1].values);
    head.layer2_weight = std::move(layers[2].values);
    head.layer2_bias = std::move(layers[3].values);
    // _sized: one per input, or refused (the Python app read a mean or std
    // of another size, to fail at first use, until 2026-12-09). The mean is
    // read and checked before the std is read, as Python's arguments are.
    const auto sized = [&](const char* name) {
        Array value = read_array(group, name);
        if (value.shape.size() != 1 || value.shape[0] != inputs) {
            damaged("ValueError", group_name + ": a " + name + " of shape " +
                                      python_shape(value.shape) + " for " +
                                      std::to_string(inputs) + " inputs");
        }
        return std::move(value.values);
    };
    head.mean = sized("mean");
    head.std = sized("std");
    return head;
}

// -- files that are not HDF5 -------------------------------------------------------

// The first bytes of a file (no more than ``most``).
std::string head_of_file(const std::string& path, size_t most) {
    std::ifstream in(from_utf8(path), std::ios::binary);
    std::string bytes(most, '\0');
    in.read(bytes.data(), static_cast<std::streamsize>(most));
    bytes.resize(static_cast<size_t>(std::max<std::streamsize>(in.gcount(), 0)));
    return bytes;
}

// Formats 1 and 2 were torch.save's: a zip whose first entry is
// "<archive>/data.pkl", stored as it is, holding the pickled dict - its
// keys plain to see.
enum class NotHdf5 { kOther, kTorch, kOldDetector };

NotHdf5 kind_of(const std::string& path) {
    const std::string bytes = head_of_file(path, size_t{1} << 20);
    if (!bytes.starts_with(std::string("PK\x03\x04", 4)) ||
        bytes.find("data.pkl") == std::string::npos) {
        return NotHdf5::kOther;
    }
    for (const char* key : {"format", "metres", "pixels", "classes", "head"}) {
        if (bytes.find(key) == std::string::npos) return NotHdf5::kTorch;
    }
    return NotHdf5::kOldDetector;
}

// os.replace(source, target): MoveFileExW with MOVEFILE_REPLACE_EXISTING.
void replace_file(const std::filesystem::path& source,
                  const std::filesystem::path& target) {
    if (MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        return;
    }
    const std::error_code failed(static_cast<int>(GetLastError()),
                                 std::system_category());
    std::string text = failed.message();
    while (!text.empty() &&
           (static_cast<unsigned char>(text.back()) <= ' ' || text.back() == '.')) {
        text.pop_back();
    }
    throw DetectorFileError("[WinError " + std::to_string(failed.value()) + "] " +
                            text + ": " + python_repr(to_utf8(source)) + " -> " +
                            python_repr(to_utf8(target)));
}

DetectorModel read_file(hid_t f) {
    DetectorModel model;
    const std::vector<std::string> classes = names_of(json_attribute(f, "classes"));
    const double metres = real_of(required(f, "metres"));
    const std::int64_t pixels = whole_of(required(f, "pixels"));
    if (!(metres > 0.0) || !(pixels > 0)) {
        damaged("ValueError", "a snippet needs a positive size in metres and in pixels");
    }
    model.metres = metres;
    model.pixels = pixels;
    model.classes = classes;
    {
        Id group = open_object(f, "detector");
        model.detector = read_head(group.get(), "/detector",
                                   static_cast<int>(classes.size()) + 1);
    }
    model.report = dict_of(json_attribute(f, "report"));
    if (has_link(f, "namer")) {
        Id group = open_object(f, "namer");
        NamerWeights namer;
        namer.classes = names_of(json_attribute(group.get(), "classes"));
        namer.head = read_head(group.get(), "/namer",
                               static_cast<int>(namer.classes.size()));
        namer.views = whole_of(required(group.get(), "views"));
        namer.net_px = whole_of(required(group.get(), "net_px"));
        // Turns of a snippet (1, 2, 8: fewer is one, more is eight), and
        // the side it is enlarged to (0: not enlarged).
        if (namer.views < -1000 || namer.views > 1000 || namer.net_px < 0 ||
            namer.net_px > 4096) {
            damaged("ValueError", "/namer: " + std::to_string(namer.views) + " views at " +
                                      std::to_string(namer.net_px) + " px");
        }
        model.namer = std::move(namer);
    }
    const Json scores = json_attribute(f, "scores");
    model.check = json_attribute(f, "check");
    model.settings = dict_of(json_attribute(f, "settings"));
    model.signature = text_of(required(f, "signature"));
    model.counts = dict_of(json_attribute(f, "counts"));
    model.trained_at = text_of(required(f, "trained_at"));
    if (scores.is_object()) model.scores = scores;
    model.training_set = text_of(required(f, "training_set"));
    // Not read by the Python app; kept to be shown.
    const auto shown = [&](const char* name) -> std::string {
        const std::optional<Value> value = attribute(f, name, nullptr);
        if (!value) {
            H5Eclear2(H5E_DEFAULT);
            return "";
        }
        return value->kind == Value::Kind::kOther ? "" : text_of(*value);
    };
    model.creator = shown("creator");
    model.network = shown("network");
    return model;
}

}  // namespace

void save(const DetectorModel& model, const std::string& path,
          const std::string& creator) {
    // Refused here what the Python app would write and not read back.
    if (const std::string wrong = model.detector.shape_error(); !wrong.empty()) {
        throw std::invalid_argument("the detector's head: " + wrong);
    }
    if (model.detector.outputs != static_cast<int>(model.classes.size()) + 1) {
        throw std::invalid_argument("the detector's head has an output for the "
                                    "background and each class");
    }
    if (model.namer) {
        if (const std::string wrong = model.namer->head.shape_error(); !wrong.empty()) {
            throw std::invalid_argument("the second look's head: " + wrong);
        }
        if (model.namer->head.outputs != static_cast<int>(model.namer->classes.size())) {
            throw std::invalid_argument("the second look's head has an output for "
                                        "each class");
        }
    }
    (void)model.spec();
    if (!model.check.is_null() && python_truthy(model.check) && !model.check.is_object()) {
        throw std::invalid_argument("the check is an object or nothing");
    }
    const std::filesystem::path target = from_utf8(path);
    std::filesystem::path temporary = target;
    temporary += ".tmp";
    const auto discard = [&] {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
    };
    try {
        Lock lock;
        Id fapl = checked(H5Pcreate(H5P_FILE_ACCESS), H5Pclose,
                          "a property list could not be made");
        H5Pset_libver_bounds(fapl.get(), H5F_LIBVER_EARLIEST, H5F_LIBVER_LATEST);
        Id file(H5Fcreate(to_utf8(temporary).c_str(), H5F_ACC_TRUNC, H5P_DEFAULT,
                          fapl.get()),
                H5Fclose);
        if (!file) fail("Unable to create file");
        const hid_t f = file.get();
        {
            Id root = checked(H5Gopen2(f, "/", H5P_DEFAULT), H5Gclose,
                              "the file's root could not be opened");
            const hid_t r = root.get();
            set_text(r, "mark", kMark);
            set_int(r, "format", kFormat);
            set_text(r, "creator", creator.empty()
                                       ? std::string(kProductName) + " " + version()
                                       : creator);
            set_text(r, "network", kNetwork);
            set_text(r, "trained_at",
                     model.trained_at.empty() ? utc_now() : model.trained_at);
            set_float(r, "metres", model.metres);
            set_int(r, "pixels", model.pixels);
            set_text(r, "signature", model.signature);
            set_text(r, "training_set", model.training_set);
            set_text(r, "classes", json_text(Json(model.classes)));
            set_text(r, "settings", json_text(object_or_empty(model.settings)));
            set_text(r, "counts", json_text(object_or_empty(model.counts)));
            set_text(r, "scores", json_text(model.scores ? *model.scores : Json(nullptr)));
            set_text(r, "report", json_text(object_or_empty(model.report)));
            set_text(r, "check", json_text(python_truthy(model.check) ? model.check
                                                                       : Json(nullptr)));
        }
        {
            Id group = create_group(f, "detector");
            write_head(group.get(), model.detector);
        }
        if (model.namer) {
            Id group = create_group(f, "namer");
            set_text(group.get(), "classes", json_text(Json(model.namer->classes)));
            set_int(group.get(), "views", model.namer->views);
            set_int(group.get(), "net_px", model.namer->net_px);
            write_head(group.get(), model.namer->head);
        }
        check(H5Fflush(f, H5F_SCOPE_LOCAL), "Unable to flush file");
        file.reset();
    } catch (...) {
        discard();
        throw;
    }
    try {
        replace_file(temporary, target);
    } catch (...) {
        discard();
        throw;
    }
}

DetectorModel load(const std::string& path) {
    const std::filesystem::path native = from_utf8(path);
    std::error_code failed;
    if (!std::filesystem::is_regular_file(native, failed)) {
        throw DetectorFileMissing("no file " + path_text(path));
    }
    bool hdf5 = false;
    {
        Lock lock;
        const htri_t answer = H5Fis_accessible(path.c_str(), H5P_DEFAULT);
        if (answer < 0) H5Eclear2(H5E_DEFAULT);
        hdf5 = answer > 0;
    }
    if (!hdf5) {
        switch (kind_of(path)) {
            case NotHdf5::kOldDetector: throw OldDetectorFile(kOldFormatText);
            case NotHdf5::kTorch:
                throw DetectorFileRefused("not a detector file this version can read");
            default: throw DetectorFileRefused("not a detector file");
        }
    }
    Lock lock;
    Id file(H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
    if (!file) fail("Unable to synchronously open file");
    const hid_t f = file.get();
    // _text(attrs.get("mark", "")) == MARK
    const std::optional<Value> mark = attribute(f, "mark", nullptr);
    if (!mark) H5Eclear2(H5E_DEFAULT);
    if (!mark || mark->kind == Value::Kind::kOther || text_of(*mark) != kMark) {
        throw DetectorFileRefused("not a detector file");
    }
    // _format(attrs) == FORMAT: int(attrs.get("format", 0)), none when
    // int() fails (a NaN, a word, an infinity).
    std::optional<std::int64_t> format = 0;
    const std::optional<Value> held = attribute(f, "format", nullptr);
    if (!held) H5Eclear2(H5E_DEFAULT);
    if (held) format = int_of(*held).value;
    if (format != kFormat) {
        throw DetectorFileRefused("not a detector file this version can read");
    }
    return read_file(f);
}

}  // namespace geolabeller::raster::detectorfile
